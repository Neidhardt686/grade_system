/* db.h - 数据库生命周期、审计日志、系统配置 */
#ifndef GS_DB_H
#define GS_DB_H

#include "sqlite_api.h"
#include "cfg.h"

#include <stddef.h>

/* 打开（必要时创建）数据库并启用外键约束。成功 0。 */
int db_open(const config_t *cfg, sqlite3 **out);

/* 建表。幂等，重复调用安全。 */
int db_init_schema(sqlite3 *db);

/* 首次初始化：写入系统配置默认值（权重等）。 */
int db_init_config(sqlite3 *db);

/* 库中还没有任何用户时返回 1 */
int db_is_empty(sqlite3 *db);

/* 灌入演示数据（3 个班 30 名学生 12 门课 120 条成绩）。成功 0。 */
int db_seed_demo(sqlite3 *db, const config_t *cfg);

/* 读整数型配置项 */
double db_cfg_double(sqlite3 *db, const char *key, double def);
int    db_cfg_int(sqlite3 *db, const char *key, int def);

/* 写审计日志。username 与 detail 可为 NULL。 */
void db_audit(sqlite3 *db, long long user_id, const char *username,
              const char *action, const char *target, const char *detail,
              const char *ip);

/* 标量查询：返回第一行第一列的整数，失败返回 def */
long long db_scalar(sqlite3 *db, const char *sql, long long def);

#endif /* GS_DB_H */
