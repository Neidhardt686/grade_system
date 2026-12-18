/* inflate.c - RFC 1951 DEFLATE 解压（只做解压）
 *
 * 结构参照 RFC 的块划分：每个块先读 BFINAL/BTYPE，再按 stored、
 * 固定 Huffman、动态 Huffman 三种方式解码。
 *
 * 这里是整个导入链路最"数学"的一段，也最容易出错，所以刻意保持
 * 单文件、无状态（除固定 Huffman 表缓存），便于用压缩向量直接对拍。
 */
#include "inflate.h"

#include <string.h>

#define MAXBITS 15

typedef struct {
    const unsigned char *in;
    size_t len;
    size_t pos;
    unsigned buf;   /* 位缓冲（LSB 在前） */
    int      cnt;   /* buf 中尚未消费的位数 */
    int      err;
} bits_t;

typedef struct {
    short count[MAXBITS + 1];
    short sym[288];
} huff_t;

/* 取 need 个比特。need 最大 16（最长额外位 13，码长码 7）。 */
static unsigned take(bits_t *b, int need)
{
    unsigned v;

    while (b->cnt < need) {
        if (b->pos >= b->len) { b->err = 1; return 0; }
        b->buf |= (unsigned)b->in[b->pos++] << b->cnt;
        b->cnt += 8;
    }
    v = b->buf & ((1u << need) - 1u);
    b->buf >>= need;
    b->cnt -= need;
    return v;
}

/* 由码长表构建规范 Huffman 表。
 * 返回 -1 表示过度订阅（码长不合法），否则返回剩余码空间：
 *   0  = 完整树；>0 = 不完整树（距离树只剩一个码时合法）。 */
static int huff_build(huff_t *h, const unsigned char *lens, int n)
{
    short offs[MAXBITS + 1];
    int sym, len, left;

    for (len = 0; len <= MAXBITS; len++) h->count[len] = 0;
    for (sym = 0; sym < n; sym++) {
        if (lens[sym] > MAXBITS) return -1;
        h->count[lens[sym]]++;
    }

    left = 1;
    for (len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;          /* 过度订阅 */
    }

    offs[1] = 0;
    for (len = 1; len < MAXBITS; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (sym = 0; sym < n; sym++) {
        if (lens[sym]) h->sym[offs[lens[sym]]++] = (short)sym;
    }
    return left;
}

static int huff_decode(bits_t *b, const huff_t *h)
{
    int code = 0, first = 0, index = 0, len;

    for (len = 1; len <= MAXBITS; len++) {
        int count;

        code |= (int)take(b, 1);
        if (b->err) return -1;
        count = h->count[len];
        if (code - first < count) return h->sym[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static const unsigned short LBASE[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const unsigned char LEXT[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const unsigned short DBASE[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577
};
static const unsigned char DEXT[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static huff_t g_fix_lit;
static huff_t g_fix_dist;
static int    g_fix_ready = 0;

static void build_fixed(void)
{
    unsigned char lens[288];
    int i;

    if (g_fix_ready) return;

    for (i = 0; i < 144; i++) lens[i] = 8;
    for (; i < 256; i++)      lens[i] = 9;
    for (; i < 280; i++)      lens[i] = 7;
    for (; i < 288; i++)      lens[i] = 8;
    huff_build(&g_fix_lit, lens, 288);

    for (i = 0; i < 30; i++) lens[i] = 5;
    huff_build(&g_fix_dist, lens, 30);

    g_fix_ready = 1;
}

static int read_dynamic_trees(bits_t *b, huff_t *lit, huff_t *dist)
{
    static const unsigned char ORD[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    unsigned char lens[288 + 30];
    huff_t lc;
    int hlit, hdist, hclen, i, n;

    hlit = (int)take(b, 5) + 257;
    hdist = (int)take(b, 5) + 1;
    hclen = (int)take(b, 4) + 4;
    if (b->err || hlit > 286 || hdist > 30) return -1;

    memset(lens, 0, sizeof(lens));
    for (i = 0; i < hclen; i++) lens[ORD[i]] = (unsigned char)take(b, 3);
    if (b->err) return -1;
    if (huff_build(&lc, lens, 19) < 0) return -1;

    memset(lens, 0, sizeof(lens));
    n = hlit + hdist;
    i = 0;
    while (i < n) {
        int s = huff_decode(b, &lc);
        if (s < 0) return -1;
        if (s < 16) {
            lens[i++] = (unsigned char)s;
        } else {
            int rep, val = 0;
            if (s == 16) {
                if (i == 0) return -1;
                val = lens[i - 1];
                rep = 3 + (int)take(b, 2);
            } else if (s == 17) {
                rep = 3 + (int)take(b, 3);
            } else {
                rep = 11 + (int)take(b, 7);
            }
            if (b->err || i + rep > n) return -1;
            while (rep-- > 0) lens[i++] = (unsigned char)val;
        }
    }

    if (huff_build(lit, lens, hlit) < 0) return -1;
    if (huff_build(dist, lens + hlit, hdist) < 0) return -1;
    return 0;
}

static int inflate_block(bits_t *b, const huff_t *lit, const huff_t *dist,
                         unsigned char *out, size_t outcap, size_t *op)
{
    for (;;) {
        int sym = huff_decode(b, lit);
        size_t len, d;
        int i, dsym;

        if (sym < 0) return -1;
        if (sym < 256) {
            if (*op >= outcap) return -1;
            out[(*op)++] = (unsigned char)sym;
            continue;
        }
        if (sym == 256) return 0;

        sym -= 257;
        if (sym >= 29) return -1;
        len = (size_t)LBASE[sym] + (size_t)take(b, LEXT[sym]);

        dsym = huff_decode(b, dist);
        if (dsym < 0 || dsym >= 30) return -1;
        d = (size_t)DBASE[dsym] + (size_t)take(b, DEXT[dsym]);
        if (b->err) return -1;

        /* 距离不能超过已有输出（LZ77 回引），否则是坏数据 */
        if (d == 0 || d > *op) return -1;
        if (*op + len > outcap) return -1;
        for (i = 0; i < (int)len; i++) {
            out[*op] = out[*op - d];
            (*op)++;
        }
    }
}

long inflate_raw(const unsigned char *in, size_t inlen,
                 unsigned char *out, size_t outcap)
{
    bits_t bs;
    size_t op = 0;
    int final;

    if (!in || !out || inlen == 0) return -1;

    memset(&bs, 0, sizeof(bs));
    bs.in = in;
    bs.len = inlen;

    do {
        int type;

        final = (int)take(&bs, 1);
        type = (int)take(&bs, 2);
        if (bs.err) return -1;

        if (type == 0) {
            unsigned len, nlen;

            /* stored：丢弃位缓冲里不足一字节的残余，重新对齐到字节边界 */
            bs.buf = 0;
            bs.cnt = 0;
            if (bs.pos + 4 > bs.len) return -1;
            len = (unsigned)in[bs.pos] | ((unsigned)in[bs.pos + 1] << 8);
            nlen = (unsigned)in[bs.pos + 2] | ((unsigned)in[bs.pos + 3] << 8);
            bs.pos += 4;
            if ((len ^ 0xFFFFu) != nlen) return -1;
            if (op + len > outcap) return -1;
            if (bs.pos + len > bs.len) return -1;
            memcpy(out + op, in + bs.pos, len);
            bs.pos += len;
            op += len;
        } else if (type == 1) {
            build_fixed();
            if (inflate_block(&bs, &g_fix_lit, &g_fix_dist, out, outcap, &op) != 0) return -1;
        } else if (type == 2) {
            huff_t lit, dist;
            if (read_dynamic_trees(&bs, &lit, &dist) != 0) return -1;
            if (inflate_block(&bs, &lit, &dist, out, outcap, &op) != 0) return -1;
        } else {
            return -1;   /* type 3 保留未定义 */
        }
        if (bs.err) return -1;
    } while (!final);

    return (long)op;
}
