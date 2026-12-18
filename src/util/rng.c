/* rng.c - 使用 Windows 内置 CSPRNG (RtlGenRandom / SystemFunction036)
 *
 * 选它而不是 BCryptGenRandom 的原因：兼容 Windows 7 以后所有版本，
 * 只需链接 advapi32.lib，且不依赖 mincrypt 头文件的具体版本。
 */
#include "rng.h"
#include "sha256.h"

#include <windows.h>
#include <stdlib.h>
#include <string.h>

BOOLEAN NTAPI SystemFunction036(PVOID Buffer, ULONG Length);

int rng_bytes(void *buf, size_t len)
{
    if (len == 0) return 0;
    if (len > 0xFFFFFFFFu) return -1;
    if (!SystemFunction036(buf, (ULONG)len)) return -1;
    return 0;
}

int rng_hex(size_t len, char *out)
{
    unsigned char tmp[64];
    unsigned char *p = tmp;

    if (len > sizeof(tmp)) {
        p = (unsigned char *)malloc(len);
        if (!p) return -1;
    }
    if (rng_bytes(p, len) != 0) {
        if (p != tmp) free(p);
        return -1;
    }
    hex_encode(p, len, out);
    if (p != tmp) {
        memset(p, 0, len);
        free(p);
    }
    return 0;
}
