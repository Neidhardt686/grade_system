/* appdir.h - 路径处理（UTF-8 内部编码）
 *
 * 关键设计：程序内部所有路径字符串一律是 UTF-8。
 * 原因：SQLite 的 sqlite3_open_v2 要求 UTF-8 文件名，而
 * GetModuleFileNameA 在中文系统上返回 GBK 字节，直接传给 SQLite
 * 会得到 SQLITE_CANTOPEN。因此这里用宽字符 API 取路径再转 UTF-8，
 * 需要调用 CRT 打开文件时再转回宽字符（app_wpath）。
 */
#ifndef GS_APPDIR_H
#define GS_APPDIR_H

#include <stddef.h>
#include <wchar.h>

#define APPDIR_MAX 1024

/* exe 所在目录（UTF-8，带结尾反斜杠）。 */
const char *app_dir(void);

/* 相对路径 → 基于 exe 目录的 UTF-8 绝对路径。成功 0。 */
int app_path(const char *rel, char *out, size_t cap);

/* 同上，但输出宽字符路径，供 _wfopen / CreateDirectoryW 使用。 */
int app_wpath(const char *rel, wchar_t *out, size_t cap);

/* 确保目录存在。成功 0。 */
int app_mkdir(const char *path_utf8);

/* 编码转换。返回写入的字符数（不含结尾 0），失败 -1。 */
int utf8_to_wide(const char *src, wchar_t *dst, size_t cap);
int wide_to_utf8(const wchar_t *src, char *dst, size_t cap);

#endif /* GS_APPDIR_H */
