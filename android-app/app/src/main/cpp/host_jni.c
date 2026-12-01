/* JNI provider for the Motoko host boundary.
 *
 * The C kernel calls mk_host_call(); this provider turns those calls into
 * HostApi.nativeDispatch() on the Java side.  No guest path or host pointer
 * crosses the boundary, only an op code and a bounded UTF-8 request.
 */
#include <errno.h>
#include <jni.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../../../../kernel/host/host.h"

static JavaVM *g_vm;
static jclass g_host_api;
static jmethodID g_dispatch;

static int attach(JNIEnv **env, int *attached) {
    *attached = 0;
    if (!g_vm) return -ENOTCONN;
    jint r = (*g_vm)->GetEnv(g_vm, (void **)env, JNI_VERSION_1_6);
    if (r == JNI_OK) return 0;
    if (r != JNI_EDETACHED) return -EIO;
    JNIEnv *e = NULL;
    if ((*g_vm)->AttachCurrentThread(g_vm, &e, NULL) != JNI_OK) return -EIO;
    *env = e;
    *attached = 1;
    return 0;
}

static int java_call(void *ctx, int op, const char *request, char *out, size_t cap) {
    (void)ctx;
    if (!out || cap == 0) return -EINVAL;
    if (!g_host_api || !g_dispatch) return -ENOTCONN;
    JNIEnv *env = NULL;
    int attached = 0;
    if (attach(&env, &attached) != 0) return -EIO;
    int rc = -EIO;
    jstring jreq = (*env)->NewStringUTF(env, request ? request : "");
    if (!jreq) goto done;
    jobject jout = (*env)->CallStaticObjectMethod(env, g_host_api, g_dispatch,
                                                  (jint)op, jreq);
    (*env)->DeleteLocalRef(env, jreq);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        goto done;
    }
    if (!jout) goto done;
    const char *s = (*env)->GetStringUTFChars(env, (jstring)jout, NULL);
    if (!s) {
        (*env)->DeleteLocalRef(env, jout);
        goto done;
    }
    size_t n = strlen(s);
    if (n >= cap) {
        rc = -EMSGSIZE;
    } else {
        memcpy(out, s, n + 1);
        rc = (int)n;
    }
    (*env)->ReleaseStringUTFChars(env, (jstring)jout, s);
    (*env)->DeleteLocalRef(env, jout);
done:
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
    return rc;
}

/* Called from NativeHost.install() on a Java thread.  FindClass works here;
 * caching a global class ref keeps later calls independent of the caller's
 * class loader. */
JNIEXPORT jboolean JNICALL
Java_dev_motoko_lts_NativeHost_install(JNIEnv *env, jclass clazz) {
    (void)clazz;
    if (!g_host_api) {
        jclass local = (*env)->FindClass(env, "dev/motoko/lts/HostApi");
        if (!local) return JNI_FALSE;
        g_host_api = (jclass)(*env)->NewGlobalRef(env, local);
        (*env)->DeleteLocalRef(env, local);
        if (!g_host_api) return JNI_FALSE;
        g_dispatch = (*env)->GetStaticMethodID(env, g_host_api, "nativeDispatch",
                                               "(ILjava/lang/String;)Ljava/lang/String;");
        if (!g_dispatch) return JNI_FALSE;
    }
    static const mk_host_ops ops = { java_call, NULL };
    mk_host_set_ops(&ops);
    return JNI_TRUE;
}

/* Direct probe used by the app to verify the JNI round-trip without a guest.
 * Returns key=value text, or "errno=-N". */
JNIEXPORT jstring JNICALL
Java_dev_motoko_lts_NativeHost_probe(JNIEnv *env, jclass clazz, jint op, jstring jreq) {
    (void)clazz;
    const char *req = jreq ? (*env)->GetStringUTFChars(env, jreq, NULL) : NULL;
    if (jreq && !req) return NULL;
    char out[512];
    int n = mk_host_call((int)op, req ? req : "", out, sizeof(out));
    if (jreq) (*env)->ReleaseStringUTFChars(env, jreq, req);
    if (n < 0) {
        snprintf(out, sizeof(out), "errno=%d", n);
    }
    return (*env)->NewStringUTF(env, out);
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    g_vm = vm;
    return JNI_VERSION_1_6;
}
