/* session.c */
#include "session.h"
#include "pwhash.h"
#include "rng.h"
#include "timestamp.h"

#include <stdio.h>
#include <string.h>

int session_login(sqlite3 *db, const char *username, const char *password,
                  int hour_valid, char *sid_out, size_t sid_cap,
                  char *csrf_out, size_t csrf_cap)
{
    sqlite3_stmt *st = NULL;
    long long uid = -1;
    int status = 0;
    int iters = 100000;
    char salt[PWHASH_SALT_HEX] = {0};
    char hash[PWHASH_HASH_HEX] = {0};
    char csrf[64];
    char sid[80];
    char ts[32];
    long long expires;

    if (!db || !username || !password || !sid_out || !csrf_out) return -1;
    sid_out[0] = '\0';
    csrf_out[0] = '\0';

    if (sq_prepare(db, "SELECT id,password_hash,pw_salt,pw_iters,status FROM users "
                       "WHERE username=?", &st) != 0) return -1;
    sq_bind_text(st, 1, username);
    if (sq_step(st) == SQ_ROW) {
        uid = sq_col_int64(st, 0);
        snprintf(hash, sizeof(hash), "%s", sq_col_text(st, 1));
        snprintf(salt, sizeof(salt), "%s", sq_col_text(st, 2));
        iters = sq_col_int(st, 3);
        status = sq_col_int(st, 4);
    }
    sq_finalize(st);

    /* 用户名不存在时也走一次散列，避免响应时间泄露账号是否存在 */
    if (uid < 0) {
        char dummy_salt[PWHASH_SALT_HEX] = {0};
        char dummy_hash[PWHASH_HASH_HEX] = {0};
        pwhash_create("x", 10000, dummy_salt, sizeof(dummy_salt),
                      dummy_hash, sizeof(dummy_hash));
        return 0;
    }

    if (pwhash_verify(password, salt, hash, iters) != 1) return 0;
    if (status != 1) return -2;

    if (rng_hex(32, sid) != 0) return -1;          /* 64 字符十六进制 */
    if (rng_hex(16, csrf) != 0) return -1;         /* 32 字符 */

    now_local_str(ts, sizeof(ts));
    expires = now_unix() + (long long)hour_valid * 3600;

    if (sq_prepare(db, "INSERT INTO sessions(token,user_id,expires_at,ip,created_at,csrf)"
                       " VALUES(?,?,?,'',?,?)", &st) != 0) return -1;
    sq_bind_text(st, 1, sid);
    sq_bind_int(st, 2, uid);
    sq_bind_int(st, 3, expires);
    sq_bind_text(st, 4, ts);
    sq_bind_text(st, 5, csrf);
    if (sq_step(st) != SQ_DONE) {
        sq_finalize(st);
        return -1;
    }
    sq_finalize(st);

    session_gc(db);

    snprintf(sid_out, sid_cap, "%s", sid);
    snprintf(csrf_out, csrf_cap, "%s", csrf);
    return 1;
}

int session_load(sqlite3 *db, const char *sid, session_user *out)
{
    sqlite3_stmt *st = NULL;

    if (!out) return 0;
    out->valid = 0;
    if (!db || !sid || !sid[0]) return 0;

    if (sq_prepare(db, "SELECT u.id,u.username,u.real_name,u.role,s.csrf "
                       "FROM sessions s JOIN users u ON u.id=s.user_id "
                       "WHERE s.token=? AND s.expires_at>? AND u.status=1", &st) != 0)
        return 0;

    sq_bind_text(st, 1, sid);
    sq_bind_int(st, 2, now_unix());

    if (sq_step(st) == SQ_ROW) {
        out->user_id = sq_col_int64(st, 0);
        snprintf(out->username, sizeof(out->username), "%s", sq_col_text(st, 1));
        snprintf(out->real_name, sizeof(out->real_name), "%s", sq_col_text(st, 2));
        snprintf(out->role, sizeof(out->role), "%s", sq_col_text(st, 3));
        snprintf(out->csrf, sizeof(out->csrf), "%s", sq_col_text(st, 4));
        out->valid = 1;
    }
    sq_finalize(st);
    return out->valid;
}

void session_destroy(sqlite3 *db, const char *sid)
{
    sqlite3_stmt *st = NULL;

    if (!db || !sid || !sid[0]) return;
    if (sq_prepare(db, "DELETE FROM sessions WHERE token=?", &st) != 0) return;
    sq_bind_text(st, 1, sid);
    sq_step(st);
    sq_finalize(st);
}

void session_gc(sqlite3 *db)
{
    sqlite3_stmt *st = NULL;

    if (sq_prepare(db, "DELETE FROM sessions WHERE expires_at<=?", &st) != 0) return;
    sq_bind_int(st, 1, now_unix());
    sq_step(st);
    sq_finalize(st);
}

int session_check_csrf(const session_user *u, const char *token)
{
    const unsigned char *a;
    const unsigned char *b;
    unsigned diff = 0;
    size_t i;

    if (!u || !u->valid || !token || !token[0] || !u->csrf[0]) return 0;
    if (strlen(u->csrf) != strlen(token)) return 0;

    a = (const unsigned char *)u->csrf;
    b = (const unsigned char *)token;
    for (i = 0; i < strlen(u->csrf); i++) diff |= (unsigned)(a[i] ^ b[i]);
    return diff == 0 ? 1 : 0;
}

int session_change_password(sqlite3 *db, long long user_id,
                            const char *old_pw, const char *new_pw, int iters)
{
    sqlite3_stmt *st = NULL;
    char salt[PWHASH_SALT_HEX] = {0};
    char hash[PWHASH_HASH_HEX] = {0};
    char new_salt[PWHASH_SALT_HEX];
    char new_hash[PWHASH_HASH_HEX];
    int stored_iters = 100000;

    if (!old_pw || !new_pw) return -1;

    if (sq_prepare(db, "SELECT password_hash,pw_salt,pw_iters FROM users WHERE id=?", &st) != 0)
        return -1;
    sq_bind_int(st, 1, user_id);
    if (sq_step(st) == SQ_ROW) {
        snprintf(hash, sizeof(hash), "%s", sq_col_text(st, 0));
        snprintf(salt, sizeof(salt), "%s", sq_col_text(st, 1));
        stored_iters = sq_col_int(st, 2);
    } else {
        sq_finalize(st);
        return -1;
    }
    sq_finalize(st);

    if (pwhash_verify(old_pw, salt, hash, stored_iters) != 1) return 1;

    if (pwhash_create(new_pw, iters, new_salt, sizeof(new_salt),
                      new_hash, sizeof(new_hash)) != 0) return -1;

    if (sq_prepare(db, "UPDATE users SET password_hash=?,pw_salt=?,pw_iters=? WHERE id=?", &st) != 0)
        return -1;
    sq_bind_text(st, 1, new_hash);
    sq_bind_text(st, 2, new_salt);
    sq_bind_int(st, 3, iters);
    sq_bind_int(st, 4, user_id);
    if (sq_step(st) != SQ_DONE) { sq_finalize(st); return -1; }
    sq_finalize(st);

    /* 改密后让该用户其他会话全部失效（当前会话由调用方决定是否保留） */
    if (sq_prepare(db, "DELETE FROM sessions WHERE user_id=?", &st) != 0) return 0;
    sq_bind_int(st, 1, user_id);
    sq_step(st);
    sq_finalize(st);
    return 0;
}
