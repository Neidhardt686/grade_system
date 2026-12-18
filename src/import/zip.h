/* zip.h - 极简 ZIP 读取（只读，够 xlsx 用）
 *
 * 只依赖中央目录定位条目，支持 stored(0) 与 deflate(8) 两种压缩方式。
 * 不支持：加密、ZIP64、多卷——这三种在教师导出的成绩表里不会出现，
 * 真遇到就明确报"无法识别"，不做静默降级。
 */
#ifndef GS_ZIP_H
#define GS_ZIP_H

#include <stddef.h>

/* 前 4 字节是 PK\3\4 视为 ZIP */
int zip_looks_like_zip(const unsigned char *p, size_t n);

/* 条目是否存在（只查中央目录，不解压） */
int zip_has(const unsigned char *zip, size_t zlen, const char *name);

/* 取出条目并解压到 out。
 * 返回字节数；-1 找不到/数据损坏/不支持的格式；-2 解压后超过 outcap。 */
long zip_read(const unsigned char *zip, size_t zlen, const char *name,
              unsigned char *out, size_t outcap);

#endif /* GS_ZIP_H */
