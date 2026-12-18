/* zip.c - 极简 ZIP 读取
 *
 * 之所以从中央目录读而不是顺序扫本地头：压缩包里的条目顺序、有无
 * 数据描述符（bit 3）都不可控，中央目录是唯一权威索引。
 */
#include "zip.h"
#include "inflate.h"

#include <string.h>

#define SIG_EOCD  0x06054b50u
#define SIG_CDIR  0x02014b50u
#define SIG_LOCAL 0x04034b50u
#define ZIP64_MARK 0xFFFFFFFFu

static unsigned rd16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static unsigned long rd32(const unsigned char *p)
{
    return (unsigned long)p[0]
         | ((unsigned long)p[1] << 8)
         | ((unsigned long)p[2] << 16)
         | ((unsigned long)p[3] << 24);
}

int zip_looks_like_zip(const unsigned char *p, size_t n)
{
    return p && n >= 4 && p[0] == 'P' && p[1] == 'K' && p[2] == 3 && p[3] == 4;
}

/* 找中央目录结束记录。注释区最长 65535，所以最多回扫 64KB+22。 */
static long find_eocd(const unsigned char *zip, size_t zlen)
{
    long off;
    long low = (long)zlen - 22;

    if (zlen < 22) return -1;
    if (low > 65535L) low = (long)zlen - (22L + 65535L);
    if (low < 0) low = 0;

    for (off = (long)zlen - 22; off >= low; off--) {
        if (rd32(zip + off) == SIG_EOCD) {
            /* 记录长度 + 注释长度应正好到文件末尾，可排除巧合匹配 */
            unsigned long clen = rd16(zip + off + 20);
            if ((unsigned long)off + 22 + clen == (unsigned long)zlen) return off;
        }
    }
    return -1;
}

typedef struct {
    const unsigned char *name;
    unsigned name_len;
    unsigned method;
    unsigned long csize;
    unsigned long usize;
    unsigned long local_off;
} centry;

/* 遍历中央目录，找第一个名字匹配的条目。
 * 返回 1 找到，0 没有，-1 结构损坏。 */
static int find_entry(const unsigned char *zip, size_t zlen, const char *want, centry *out)
{
    long eocd = find_eocd(zip, zlen);
    unsigned long pos, n, i;
    unsigned count;

    if (eocd < 0) return -1;
    pos = rd32(zip + eocd + 16);
    count = rd16(zip + eocd + 10);
    if (pos >= (unsigned long)zlen) return -1;

    n = (unsigned long)eocd;
    for (i = 0; i < count; i++) {
        unsigned nl, el, cl, ml;

        if (pos + 46 > n) return -1;
        if (rd32(zip + pos) != SIG_CDIR) return -1;

        ml = rd16(zip + pos + 10);
        out->csize = rd32(zip + pos + 20);
        out->usize = rd32(zip + pos + 24);
        nl = rd16(zip + pos + 28);
        el = rd16(zip + pos + 30);
        cl = rd16(zip + pos + 32);
        out->local_off = rd32(zip + pos + 42);
        out->name = zip + pos + 46;
        out->name_len = nl;
        out->method = ml;

        if (pos + 46 + nl + el + cl > n) return -1;

        if (strlen(want) == nl && _strnicmp((const char *)out->name, want, (size_t)nl) == 0) {
            return 1;
        }
        pos += 46 + nl + el + cl;
    }
    return 0;
}

int zip_has(const unsigned char *zip, size_t zlen, const char *name)
{
    centry e;
    return find_entry(zip, zlen, name, &e) == 1;
}

long zip_read(const unsigned char *zip, size_t zlen, const char *name,
              unsigned char *out, size_t outcap)
{
    centry e;
    unsigned long dpos;
    unsigned nl, el;

    if (!zip || !name || !out) return -1;
    if (find_entry(zip, zlen, name, &e) != 1) return -1;

    /* ZIP64 的尺寸字段是 0xFFFFFFFF 占位，真实值在扩展字段里，这里不支持 */
    if (e.usize == ZIP64_MARK || e.local_off == ZIP64_MARK) return -1;
    if (e.usize > outcap) return -2;

    if (e.local_off + 30 > (unsigned long)zlen) return -1;
    if (rd32(zip + e.local_off) != SIG_LOCAL) return -1;
    nl = rd16(zip + e.local_off + 26);
    el = rd16(zip + e.local_off + 28);
    dpos = e.local_off + 30 + nl + el;
    if (dpos + e.csize > (unsigned long)zlen) return -1;

    if (e.method == 0) {
        if (e.csize > outcap) return -2;
        memcpy(out, zip + dpos, e.csize);
        return (long)e.csize;
    }
    if (e.method == 8) {
        long got = inflate_raw(zip + dpos, e.csize, out, outcap);
        if (got < 0) return -1;
        return got;
    }
    return -1;
}
