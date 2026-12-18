/* sqlite_api.h - 系统自带 SQLite 的动态加载封装
 *
 * 设计意图（重要）：
 *   本头文件故意不暴露 sqlite3_exec 之外的"拼接式"接口给业务层，
 *   所有查询都必须走 sq_prepare + sq_bind_* + sq_step 的参数绑定路径。
 *   这在结构上杜绝了 SQL 注入的可能——不是靠开发者记得转义。
 *
 * 依赖：Windows 10 自带的 C:\Windows\System32\winsqlite3.dll
 *       运行时用 LoadLibrary 加载，编译期不需要 sqlite3.lib / sqlite3.h
 */
#ifndef GS_SQLITE_API_H
#define GS_SQLITE_API_H

#include <stddef.h>

typedef struct sqlite3      sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;

/* sqlite3_step 返回值 */
#define SQ_ROW      100
#define SQ_DONE     101

/* sqlite3_bind_text 的生命周期标志 */
#define SQ_STATIC   0
#define SQ_TRANSIENT (-1)

/* 一次性初始化：加载 DLL 并解析全部函数指针。成功 0，失败 -1。 */
int  sq_init(void);
const char *sq_version(void);

int  sq_open(const char *path, sqlite3 **out_db);
int  sq_close(sqlite3 *db);
const char *sq_errmsg(sqlite3 *db);
int  sq_errcode(sqlite3 *db);

/* 执行无返回值的语句（DDL / 没有占位符的语句）。返回 0 成功。 */
int  sq_exec(sqlite3 *db, const char *sql);

/* 带错误信息缓冲的 exec,便于建库时把失败原因写给用户 */
int  sq_exec_err(sqlite3 *db, const char *sql, char *errbuf, size_t errlen);

int  sq_prepare(sqlite3 *db, const char *sql, sqlite3_stmt **out_stmt);
int  sq_step(sqlite3_stmt *stmt);
int  sq_reset(sqlite3_stmt *stmt);
int  sq_finalize(sqlite3_stmt *stmt);
int  sq_clear_bindings(sqlite3_stmt *stmt);

int  sq_bind_text(sqlite3_stmt *stmt, int idx, const char *text);
int  sq_bind_int(sqlite3_stmt *stmt, int idx, long long v);
int  sq_bind_double(sqlite3_stmt *stmt, int idx, double v);
int  sq_bind_null(sqlite3_stmt *stmt, int idx);

int         sq_col_int(sqlite3_stmt *stmt, int col);
long long   sq_col_int64(sqlite3_stmt *stmt, int col);
double      sq_col_double(sqlite3_stmt *stmt, int col);
const char *sq_col_text(sqlite3_stmt *stmt, int col);
int         sq_col_isnull(sqlite3_stmt *stmt, int col);
int         sq_col_count(sqlite3_stmt *stmt);

long long sq_last_insert_id(sqlite3 *db);
int       sq_changes(sqlite3 *db);

#endif /* GS_SQLITE_API_H */
