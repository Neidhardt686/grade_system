/* sha256.h - SHA-256 / HMAC-SHA256 / PBKDF2-HMAC-SHA256
 *
 * 纯 C11 实现，无外部依赖。用于密码散列（PBKDF2）与会话令牌派生。
 * 所有函数对输入长度无假设，可处理任意二进制数据。
 */
#ifndef GS_SHA256_H
#define GS_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SHA256_DIGEST_LEN 32
#define SHA256_BLOCK_LEN  64

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[SHA256_BLOCK_LEN];
    size_t   buflen;
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const void *data, size_t len);
void sha256_final(sha256_ctx *ctx, uint8_t out[SHA256_DIGEST_LEN]);

/* 一次性接口 */
void sha256(const void *data, size_t len, uint8_t out[SHA256_DIGEST_LEN]);
void hmac_sha256(const void *key, size_t keylen,
                 const void *msg, size_t msglen,
                 uint8_t out[SHA256_DIGEST_LEN]);

/* PBKDF2-HMAC-SHA256。out 可为任意长度（标准允许截断/扩展）。 */
void pbkdf2_sha256(const void *pw, size_t pwlen,
                   const void *salt, size_t saltlen,
                   uint32_t iterations,
                   uint8_t *out, size_t outlen);

/* 辅助：二进制转小写十六进制字符串，out 需 (len*2+1) 字节 */
void hex_encode(const uint8_t *in, size_t len, char *out);
/* 辅助：十六进制字符串转二进制，返回实际解出的字节数，非法字符返回 0 */
size_t hex_decode(const char *hex, uint8_t *out, size_t outcap);

#endif /* GS_SHA256_H */
