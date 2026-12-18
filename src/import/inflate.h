/* inflate.h - RFC 1951 DEFLATE 解压（raw 流，不含 zlib 头）
 *
 * 为什么要自己写：xlsx 是一个 ZIP，工作表 XML 以 deflate 压缩存放。
 * 本工程坚持单 exe、不依赖第三方 DLL（SQLite 用系统自带的 winsqlite3），
 * 而 MinGW 默认不带 zlib，所以这里实现一个只做解压的最小实现。
 *
 * 覆盖：stored / 固定 Huffman / 动态 Huffman 三类块。
 * 不支持：加密 ZIP、ZIP64、多卷压缩包。
 */
#ifndef GS_INFLATE_H
#define GS_INFLATE_H

#include <stddef.h>

/* 解压 raw deflate 流。
 * 成功返回写入 out 的字节数；数据损坏或输出超过 outcap 返回 -1。
 * outcap 同时充当压缩炸弹的硬上限——调用方必须给一个业务上合理的值。 */
long inflate_raw(const unsigned char *in, size_t inlen,
                 unsigned char *out, size_t outcap);

#endif /* GS_INFLATE_H */
