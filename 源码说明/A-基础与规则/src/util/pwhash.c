/* pwhash.c */
#include "pwhash.h"
#include "rng.h"
#include "sha256.h"

#include <string.h>

int pwhash_create(const char *plain, int iterations,
                  char *salt_hex, size_t salt_cap,
                  char *hash_hex, size_t hash_cap)
{
    unsigned char salt[PWHASH_SALT_BYTES];
    unsigned char hash[32];

    if (!plain || !salt_hex || !hash_hex) return -1;
    if (salt_cap < PWHASH_SALT_HEX || hash_cap < PWHASH_HASH_HEX) return -1;
    if (iterations < 1) iterations = 1;

    if (rng_bytes(salt, sizeof(salt)) != 0) return -1;

    pbkdf2_sha256(plain, strlen(plain), salt, sizeof(salt),
                  (uint32_t)iterations, hash, sizeof(hash));

    hex_encode(salt, sizeof(salt), salt_hex);
    hex_encode(hash, sizeof(hash), hash_hex);
    return 0;
}

int pwhash_verify(const char *plain, const char *salt_hex,
                  const char *hash_hex, int iterations)
{
    unsigned char salt[PWHASH_SALT_BYTES];
    unsigned char expect[32];
    unsigned char got[32];
    size_t sn, hn;
    unsigned diff = 0;
    size_t i;

    if (!plain || !salt_hex || !hash_hex) return -1;
    if (iterations < 1) iterations = 1;

    sn = hex_decode(salt_hex, salt, sizeof(salt));
    hn = hex_decode(hash_hex, expect, sizeof(expect));
    if (sn != sizeof(salt) || hn != sizeof(expect)) return 0;

    pbkdf2_sha256(plain, strlen(plain), salt, sn,
                  (uint32_t)iterations, got, sizeof(got));

    /* 常量时间比较：避免按字节提前返回泄露信息 */
    for (i = 0; i < sizeof(got); i++) diff |= (unsigned)(got[i] ^ expect[i]);
    return diff == 0 ? 1 : 0;
}
