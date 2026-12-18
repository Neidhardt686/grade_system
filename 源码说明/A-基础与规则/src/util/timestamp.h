/* timestamp.h - 本地时间字符串（不依赖 SQLite 日期函数）
 *
 * 背景：Windows 自带的 winsqlite3.dll 中 datetime()/strftime() 不可用
 * （实测返回空串），因此所有时间戳必须在 C 侧生成后作为参数绑定，
 * 表结构里也不再使用 DEFAULT (datetime(...))。
 */
#ifndef GS_TIMESTAMP_H
#define GS_TIMESTAMP_H

#include <stddef.h>

/* 本地时间 "2026-12-04 23:35:12"，写入 *out */
void now_local_str(char *out, size_t cap);

/* 本地日期 "2026-12-04" */
void today_local_str(char *out, size_t cap);

/* Unix 时间戳（秒），用于会话过期判断 */
long long now_unix(void);

#endif /* GS_TIMESTAMP_H */
