/* rng.h - 密码学安全随机数
 *
 * 用于生成密码盐（16 字节）与会话令牌（32 字节）。
 * 必须使用系统 CSPRNG，不能用 rand()——rand() 可预测，会让会话令牌可被猜测。
 */
#ifndef GS_RNG_H
#define GS_RNG_H

#include <stddef.h>

/* 填充 buf 共 len 字节。成功返回 0，失败返回 -1。 */
int rng_bytes(void *buf, size_t len);

/* 生成 len 字节随机数据的十六进制字符串，out 需 (len*2+1) 字节。 */
int rng_hex(size_t len, char *out);

#endif /* GS_RNG_H */
