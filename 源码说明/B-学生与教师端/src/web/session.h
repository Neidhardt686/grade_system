/* session.h - 登录会话与角色
 *
 * 设计要点：
 *   1. 会话令牌与 CSRF 令牌分离。令牌放 HttpOnly Cookie（JS 读不到），
 *      CSRF 令牌放表单隐藏域，两者都对不上则拒绝 POST。
 *   2. 角色判定在这里完成，界面层的菜单只是"显示"，不承担权限职责。
 */
#ifndef GS_SESSION_H
#define GS_SESSION_H

#include "sqlite_api.h"

#include <stddef.h>

#define SESS_ROLE_STUDENT "student"
#define SESS_ROLE_TEACHER "teacher"
#define SESS_ROLE_ADMIN   "admin"

typedef struct {
    long long user_id;
    char username[64];
    char real_name[96];
    char role[16];
    char csrf[64];
    int  valid;
} session_user;

/* 登录。返回 1 成功，0 用户名或密码错误，-2 账号被停用，-1 内部错误。 */
int session_login(sqlite3 *db, const char *username, const char *password,
                  int hour_valid, char *sid_out, size_t sid_cap,
                  char *csrf_out, size_t csrf_cap);

/* 校验令牌。有效返回 1 并填充 out。 */
int session_load(sqlite3 *db, const char *sid, session_user *out);

void session_destroy(sqlite3 *db, const char *sid);

/* 清理过期会话记录 */
void session_gc(sqlite3 *db);

/* 修改密码。成功 0；原密码错误 1；其他 -1。 */
int session_change_password(sqlite3 *db, long long user_id,
                            const char *old_pw, const char *new_pw, int iters);

/* 校验 CSRF 令牌 */
int session_check_csrf(const session_user *u, const char *token);

#endif /* GS_SESSION_H */
