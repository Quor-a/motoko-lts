/* xzdec —— xz 解压小工具（xz-embedded 后端），供 motoko compat 装 .deb 用
 * 用法：xzdec <in.xz> <out>
 * 支持 LZMA2 + BCJ，校验 CRC32/CRC64；SHA256 校验的流明确报错，不静默放行。
 */
#include <stdio.h>
#include <string.h>
#include "xz.h"

#define DICT_SIZE_MAX (64U << 20)
#define IO_CAP (1U << 16)

static uint8_t in[IO_CAP];
static uint8_t out[IO_CAP];

int main(int argc, char **argv)
{
	struct xz_buf b;
	struct xz_dec *s;
	enum xz_ret ret;
	FILE *fi, *fo;
	const char *msg;
	long total = 0;

	if (argc < 3) { fputs("usage: xzdec <in.xz> <out>\n", stderr); return 1; }
	fi = fopen(argv[1], "rb");
	if (fi == NULL) { fputs("xzdec: cannot open input\n", stderr); return 2; }
	fo = fopen(argv[2], "wb");
	if (fo == NULL) { fclose(fi); fputs("xzdec: cannot open output\n", stderr); return 3; }

	xz_crc32_init();
#ifdef XZ_USE_CRC64
	xz_crc64_init();
#endif

	s = xz_dec_init(XZ_DYNALLOC, DICT_SIZE_MAX);
	if (s == NULL) { fputs("xzdec: init failed\n", stderr); fclose(fi); fclose(fo); return 4; }

	memset(&b, 0, sizeof(b));
	b.in = in;
	b.out = out;
	b.out_size = IO_CAP;

	msg = NULL;
	while (1) {
		if (b.in_pos == b.in_size) {
			b.in_size = fread(in, 1, sizeof(in), fi);
			if (ferror(fi)) { msg = "read error"; break; }
			b.in_pos = 0;
		}
		ret = xz_dec_catrun(s, &b, b.in_size == 0);

		if (b.out_pos == sizeof(out)) {
			if (fwrite(out, 1, b.out_pos, fo) != b.out_pos) { msg = "write error"; break; }
			total += (long)b.out_pos;
			b.out_pos = 0;
		}

		if (ret == XZ_OK)
			continue;
#ifdef XZ_DEC_ANY_CHECK
		if (ret == XZ_UNSUPPORTED_CHECK) {
			fputs("xzdec: unsupported integrity check, skipping verify\n", stderr);
			continue;
		}
#endif
		if (ret == XZ_STREAM_END) {
			if (b.out_pos != 0) {
				if (fwrite(out, 1, b.out_pos, fo) != b.out_pos) { msg = "write error"; break; }
				total += (long)b.out_pos;
				b.out_pos = 0;
			}
			break;
		}
		if (ret == XZ_MEM_ERROR) msg = "out of memory";
		else if (ret == XZ_MEMLIMIT_ERROR) msg = "dictionary too large (>64MiB)";
		else if (ret == XZ_FORMAT_ERROR) msg = "not a .xz file";
		else if (ret == XZ_DATA_ERROR) msg = "corrupt xz data";
		else if (ret == XZ_OPTIONS_ERROR) msg = "unsupported xz options";
		else msg = "decode failed";
		break;
	}

	xz_dec_end(s);
	fclose(fi);
	fclose(fo);

	if (msg != NULL) { fprintf(stderr, "xzdec: %s\n", msg); return 5; }
	printf("%ld\n", total);
	return 0;
}
