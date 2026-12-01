package dev.motoko.lts;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Boot / package-replaced receiver. The OEM autostart switch is outside our control. */
public final class BootReceiver extends BroadcastReceiver {
    @Override public void onReceive(Context context, Intent intent) {
        if (intent == null || intent.getAction() == null) return;
        String a = intent.getAction();
        if (Intent.ACTION_BOOT_COMPLETED.equals(a)
                || Intent.ACTION_MY_PACKAGE_REPLACED.equals(a)
                || "android.intent.action.QUICKBOOT_POWERON".equals(a)) {
            if (Prefs.keepAlive(context)) KeepAliveService.start(context);
        }
    }
}
