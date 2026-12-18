/* pwhash.h - 密码散列（PBKDF2-HMAC-SHA256）
 *
 * 存储格式：salt 与 hash 都以十六进制字符串存进 users 表两列。
 * 迭代次数不写死在代码里，由调用方从配置传入，便于以后提升强度。
 */
#ifndef GS_PWHASH_H
#define GS_PWHASH_H

#include <stddef.h>

#define PWHASH_SALT_BYTES 16
#define PWHASH_SALT_HEX   (PWHASH_SALT_BYTES * 2 + 1)   /* 33 */
#define PWHASH_HASH_HEX   (32 * 2 + 1)                  /* 65 */

/* 生成新密码散列：随机盐 + PBKDF2。成功 0。 */
int pwhash_create(const char *plain, int iterations,
                  char *salt_hex, size_t salt_cap,
                  char *hash_hex, size_t hash_cap);

/* 校验密码。匹配返回 1，不匹配返回 0，参数错误返回 -1。 */
int pwhash_verify(const char *plain, const char *salt_hex,
                  const char *hash_hex, int iterations);

#endif /* GS_PWHASH_H */
