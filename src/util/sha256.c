/* sha256.c - FIPS 180-4 SHA-256 + RFC 2104 HMAC + RFC 8018 PBKDF2 实现 */
#include "sha256.h"

#include <stdlib.h>
#include <string.h>

static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define CH(x, y, z)  (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define BSIG0(x) (ROTR(x, 2) ^ ROTR(x, 13) ^ ROTR(x, 22))
#define BSIG1(x) (ROTR(x, 6) ^ ROTR(x, 11) ^ ROTR(x, 25))
#define SSIG0(x) (ROTR(x, 7) ^ ROTR(x, 18) ^ ((x) >> 3))
#define SSIG1(x) (ROTR(x, 17) ^ ROTR(x, 19) ^ ((x) >> 10))

void sha256_init(sha256_ctx *ctx)
{
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

static void sha256_compress(uint32_t state[8], const uint8_t blk[SHA256_BLOCK_LEN])
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)blk[i * 4] << 24) |
               ((uint32_t)blk[i * 4 + 1] << 16) |
               ((uint32_t)blk[i * 4 + 2] << 8) |
               ((uint32_t)blk[i * 4 + 3]);
    }
    for (i = 16; i < 64; i++) {
        w[i] = SSIG1(w[i - 2]) + w[i - 7] + SSIG0(w[i - 15]) + w[i - 16];
    }

    a = state[0]; b = state[1]; c = state[2]; d = state[3];
    e = state[4]; f = state[5]; g = state[6]; h = state[7];

    for (i = 0; i < 64; i++) {
        uint32_t t1 = h + BSIG1(e) + CH(e, f, g) + K[i] + w[i];
        uint32_t t2 = BSIG0(a) + MAJ(a, b, c);
        h = g; g = f; f = e;
        e = d + t1;
        d = c; c = b; b = a;
        a = t1 + t2;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void sha256_update(sha256_ctx *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;

    ctx->bitlen += (uint64_t)len * 8u;

    if (ctx->buflen > 0) {
        size_t need = SHA256_BLOCK_LEN - ctx->buflen;
        size_t take = (len < need) ? len : need;
        memcpy(ctx->buf + ctx->buflen, p, take);
        ctx->buflen += take;
        p += take;
        len -= take;
        if (ctx->buflen == SHA256_BLOCK_LEN) {
            sha256_compress(ctx->state, ctx->buf);
            ctx->buflen = 0;
        }
    }

    while (len >= SHA256_BLOCK_LEN) {
        sha256_compress(ctx->state, p);
        p += SHA256_BLOCK_LEN;
        len -= SHA256_BLOCK_LEN;
    }

    if (len > 0) {
        memcpy(ctx->buf, p, len);
        ctx->buflen = len;
    }
}

void sha256_final(sha256_ctx *ctx, uint8_t out[SHA256_DIGEST_LEN])
{
    uint64_t bitlen = ctx->bitlen;
    size_t i;

    /* 追加 0x80 */
    ctx->buf[ctx->buflen++] = 0x80;

    if (ctx->buflen > SHA256_BLOCK_LEN - 8) {
        memset(ctx->buf + ctx->buflen, 0, SHA256_BLOCK_LEN - ctx->buflen);
        sha256_compress(ctx->state, ctx->buf);
        ctx->buflen = 0;
    }

    memset(ctx->buf + ctx->buflen, 0, SHA256_BLOCK_LEN - 8 - ctx->buflen);
    for (i = 0; i < 8; i++) {
        ctx->buf[SHA256_BLOCK_LEN - 1 - i] = (uint8_t)(bitlen >> (i * 8));
    }
    sha256_compress(ctx->state, ctx->buf);

    for (i = 0; i < 8; i++) {
        out[i * 4]     = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(ctx->state[i]);
    }
    memset(ctx, 0, sizeof(*ctx));
}

void sha256(const void *data, size_t len, uint8_t out[SHA256_DIGEST_LEN])
{
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

void hmac_sha256(const void *key, size_t keylen,
                 const void *msg, size_t msglen,
                 uint8_t out[SHA256_DIGEST_LEN])
{
    uint8_t k[SHA256_BLOCK_LEN];
    uint8_t ipad[SHA256_BLOCK_LEN];
    uint8_t opad[SHA256_BLOCK_LEN];
    uint8_t inner[SHA256_DIGEST_LEN];
    sha256_ctx ctx;
    size_t i;

    memset(k, 0, sizeof(k));
    if (keylen > SHA256_BLOCK_LEN) {
        sha256(key, keylen, k);          /* 超长密钥先散列，剩余补零 */
    } else if (keylen > 0) {
        memcpy(k, key, keylen);
    }

    for (i = 0; i < SHA256_BLOCK_LEN; i++) {
        ipad[i] = (uint8_t)(k[i] ^ 0x36);
        opad[i] = (uint8_t)(k[i] ^ 0x5c);
    }

    sha256_init(&ctx);
    sha256_update(&ctx, ipad, SHA256_BLOCK_LEN);
    sha256_update(&ctx, msg, msglen);
    sha256_final(&ctx, inner);

    sha256_init(&ctx);
    sha256_update(&ctx, opad, SHA256_BLOCK_LEN);
    sha256_update(&ctx, inner, SHA256_DIGEST_LEN);
    sha256_final(&ctx, out);

    memset(k, 0, sizeof(k));
    memset(ipad, 0, sizeof(ipad));
    memset(opad, 0, sizeof(opad));
}

void pbkdf2_sha256(const void *pw, size_t pwlen,
                   const void *salt, size_t saltlen,
                   uint32_t iterations,
                   uint8_t *out, size_t outlen)
{
    uint8_t u[SHA256_DIGEST_LEN];
    uint8_t t[SHA256_DIGEST_LEN];
    uint8_t *blk;
    size_t blklen = saltlen + 4;
    uint32_t counter = 1;
    size_t done = 0;
    uint32_t it;
    size_t i;

    if (iterations == 0) iterations = 1;

    blk = (uint8_t *)malloc(blklen ? blklen : 1);
    if (!blk) return;

    if (saltlen > 0) memcpy(blk, salt, saltlen);

    while (done < outlen) {
        blk[saltlen]     = (uint8_t)(counter >> 24);
        blk[saltlen + 1] = (uint8_t)(counter >> 16);
        blk[saltlen + 2] = (uint8_t)(counter >> 8);
        blk[saltlen + 3] = (uint8_t)(counter);

        hmac_sha256(pw, pwlen, blk, blklen, u);
        memcpy(t, u, SHA256_DIGEST_LEN);

        for (it = 1; it < iterations; it++) {
            hmac_sha256(pw, pwlen, u, SHA256_DIGEST_LEN, u);
            for (i = 0; i < SHA256_DIGEST_LEN; i++) t[i] ^= u[i];
        }

        {
            size_t take = outlen - done;
            if (take > SHA256_DIGEST_LEN) take = SHA256_DIGEST_LEN;
            memcpy(out + done, t, take);
            done += take;
        }
        counter++;
    }

    memset(blk, 0, blklen ? blklen : 1);
    free(blk);
    memset(u, 0, sizeof(u));
    memset(t, 0, sizeof(t));
}

void hex_encode(const uint8_t *in, size_t len, char *out)
{
    static const char hex[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < len; i++) {
        out[i * 2]     = hex[(in[i] >> 4) & 0x0f];
        out[i * 2 + 1] = hex[in[i] & 0x0f];
    }
    out[len * 2] = '\0';
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

size_t hex_decode(const char *hex, uint8_t *out, size_t outcap)
{
    size_t n = strlen(hex);
    size_t i;
    if (n % 2 != 0) return 0;
    if (n / 2 > outcap) return 0;
    for (i = 0; i < n; i += 2) {
        int hi = hex_val(hex[i]);
        int lo = hex_val(hex[i + 1]);
        if (hi < 0 || lo < 0) return 0;
        out[i / 2] = (uint8_t)((hi << 4) | lo);
    }
    return n / 2;
}
