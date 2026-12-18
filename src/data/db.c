/* db.c - 建表、初始配置、演示数据、审计日志
 *
 * 注意：本系统不使用 SQLite 的 datetime()/strftime()，因为
 * winsqlite3.dll 中它们返回空串。所有时间戳由 timestamp.h 生成后绑定。
 */
#include "db.h"
#include "appdir.h"
#include "pwhash.h"
#include "timestamp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* 表结构                                                              */
/* ------------------------------------------------------------------ */
static const char *SCHEMA_SQL =
"CREATE TABLE IF NOT EXISTS users ("
"  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
"  username      TEXT    NOT NULL UNIQUE,"
"  password_hash TEXT    NOT NULL,"
"  pw_salt       TEXT    NOT NULL,"
"  pw_iters      INTEGER NOT NULL DEFAULT 100000,"
"  role          TEXT    NOT NULL,"
"  real_name     TEXT    NOT NULL,"
"  status        INTEGER NOT NULL DEFAULT 1,"
"  created_at    TEXT    NOT NULL DEFAULT ''"
");"

"CREATE TABLE IF NOT EXISTS classes ("
"  id         INTEGER PRIMARY KEY AUTOINCREMENT,"
"  name       TEXT    NOT NULL UNIQUE,"
"  major      TEXT    NOT NULL,"
"  grade_year INTEGER NOT NULL"
");"

"CREATE TABLE IF NOT EXISTS students ("
"  id         INTEGER PRIMARY KEY AUTOINCREMENT,"
"  user_id    INTEGER NOT NULL UNIQUE REFERENCES users(id) ON DELETE CASCADE,"
"  student_no TEXT    NOT NULL UNIQUE,"
"  name       TEXT    NOT NULL,"
"  class_id   INTEGER NOT NULL REFERENCES classes(id),"
"  phone      TEXT    NOT NULL DEFAULT '',"
"  email      TEXT    NOT NULL DEFAULT ''"
");"

"CREATE TABLE IF NOT EXISTS teachers ("
"  id         INTEGER PRIMARY KEY AUTOINCREMENT,"
"  user_id    INTEGER NOT NULL UNIQUE REFERENCES users(id) ON DELETE CASCADE,"
"  teacher_no TEXT    NOT NULL UNIQUE,"
"  name       TEXT    NOT NULL,"
"  dept       TEXT    NOT NULL DEFAULT '',"
"  phone      TEXT    NOT NULL DEFAULT '',"
"  email      TEXT    NOT NULL DEFAULT ''"
");"

"CREATE TABLE IF NOT EXISTS courses ("
"  id         INTEGER PRIMARY KEY AUTOINCREMENT,"
"  code       TEXT    NOT NULL,"
"  name       TEXT    NOT NULL,"
"  credit     REAL    NOT NULL,"
"  hours      INTEGER NOT NULL DEFAULT 0,"
"  semester   TEXT    NOT NULL,"
"  teacher_id INTEGER REFERENCES teachers(id),"
"  class_id   INTEGER REFERENCES classes(id),"
"  UNIQUE(code, class_id, semester)"
");"

"CREATE TABLE IF NOT EXISTS enrollments ("
"  id         INTEGER PRIMARY KEY AUTOINCREMENT,"
"  student_id INTEGER NOT NULL REFERENCES students(id) ON DELETE CASCADE,"
"  course_id  INTEGER NOT NULL REFERENCES courses(id) ON DELETE CASCADE,"
"  semester   TEXT    NOT NULL,"
"  UNIQUE(student_id, course_id, semester)"
");"

"CREATE TABLE IF NOT EXISTS grades ("
"  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
"  enrollment_id INTEGER NOT NULL REFERENCES enrollments(id) ON DELETE CASCADE,"
"  attempt       TEXT    NOT NULL DEFAULT '正常',"
"  regular_score REAL,"
"  midterm_score REAL,"
"  final_score   REAL,"
"  total_score   REAL,"
"  entered_by    INTEGER REFERENCES users(id),"
"  created_at    TEXT    NOT NULL DEFAULT '',"
"  updated_at    TEXT"
");"

"CREATE TABLE IF NOT EXISTS sessions ("
"  token      TEXT    PRIMARY KEY,"
"  user_id    INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
"  expires_at INTEGER NOT NULL,"
"  ip         TEXT    NOT NULL DEFAULT '',"
"  created_at TEXT    NOT NULL DEFAULT '',"
"  csrf       TEXT    NOT NULL DEFAULT ''"
");"

"CREATE TABLE IF NOT EXISTS audit_logs ("
"  id         INTEGER PRIMARY KEY AUTOINCREMENT,"
"  user_id    INTEGER,"
"  username   TEXT    NOT NULL DEFAULT '',"
"  action     TEXT    NOT NULL,"
"  target     TEXT    NOT NULL DEFAULT '',"
"  detail     TEXT    NOT NULL DEFAULT '',"
"  ip         TEXT    NOT NULL DEFAULT '',"
"  created_at TEXT    NOT NULL DEFAULT ''"
");"

"CREATE TABLE IF NOT EXISTS system_config ("
"  key   TEXT PRIMARY KEY,"
"  value TEXT NOT NULL"
");"

"CREATE INDEX IF NOT EXISTS idx_grades_enroll   ON grades(enrollment_id);"
"CREATE INDEX IF NOT EXISTS idx_enroll_student  ON enrollments(student_id);"
"CREATE INDEX IF NOT EXISTS idx_enroll_course   ON enrollments(course_id);"
"CREATE INDEX IF NOT EXISTS idx_sessions_expire ON sessions(expires_at);"
"CREATE INDEX IF NOT EXISTS idx_audit_time      ON audit_logs(created_at);";

int db_open(const config_t *cfg, sqlite3 **out)
{
    char path[512];
    sqlite3 *db = NULL;
    int rc;

    if (app_path(cfg->db_rel, path, sizeof(path)) != 0) return -1;

    rc = sq_open(path, &db);
    if (rc != 0) return -1;

    sq_exec(db, "PRAGMA busy_timeout = 3000;");
    sq_exec(db, "PRAGMA foreign_keys = ON;");

    *out = db;
    return 0;
}

int db_init_schema(sqlite3 *db)
{
    char err[512];
    if (sq_exec_err(db, SCHEMA_SQL, err, sizeof(err)) != 0) {
        fprintf(stderr, "[db] 建表失败: %s\n", err);
        return -1;
    }

    /* 轻量迁移：CREATE TABLE IF NOT EXISTS 不会给已存在的表补列，
     * 所以要单独补后加的字段。列已存在时 ALTER 会失败，忽略即可。 */
    sq_exec(db, "ALTER TABLE sessions ADD COLUMN csrf TEXT NOT NULL DEFAULT ''");
    /* 教师联系方式：个人中心上线后才有，老库需要补列 */
    sq_exec(db, "ALTER TABLE teachers ADD COLUMN phone TEXT NOT NULL DEFAULT ''");
    sq_exec(db, "ALTER TABLE teachers ADD COLUMN email TEXT NOT NULL DEFAULT ''");

    return 0;
}

static void cfg_set(sqlite3 *db, const char *key, const char *value)
{
    sqlite3_stmt *st = NULL;
    if (sq_prepare(db, "INSERT OR IGNORE INTO system_config(key,value) VALUES(?,?)", &st) != 0)
        return;
    sq_bind_text(st, 1, key);
    sq_bind_text(st, 2, value);
    sq_step(st);
    sq_finalize(st);
}

int db_init_config(sqlite3 *db)
{
    /* 权重默认 30/70（用户选定口径）。存表而非写死代码，
     * 以后院系要求改成 20/80 只需一条 SQL，不必重新编译。 */
    cfg_set(db, "weight_regular", "0.3");
    cfg_set(db, "weight_final", "0.7");
    cfg_set(db, "gpa_scale", "5.0");
    cfg_set(db, "grade_open", "1");
    cfg_set(db, "school_name", "示例大学");
    return 0;
}

int db_is_empty(sqlite3 *db)
{
    return db_scalar(db, "SELECT COUNT(*) FROM users", 0) == 0;
}

long long db_scalar(sqlite3 *db, const char *sql, long long def)
{
    sqlite3_stmt *st = NULL;
    long long v = def;

    if (sq_prepare(db, sql, &st) != 0) return def;
    if (sq_step(st) == SQ_ROW) v = sq_col_int64(st, 0);
    sq_finalize(st);
    return v;
}

double db_cfg_double(sqlite3 *db, const char *key, double def)
{
    sqlite3_stmt *st = NULL;
    double v = def;

    if (sq_prepare(db, "SELECT value FROM system_config WHERE key=?", &st) != 0)
        return def;
    sq_bind_text(st, 1, key);
    if (sq_step(st) == SQ_ROW) {
        const char *t = sq_col_text(st, 0);
        if (t && *t) v = atof(t);
    }
    sq_finalize(st);
    return v;
}

int db_cfg_int(sqlite3 *db, const char *key, int def)
{
    return (int)db_cfg_double(db, key, (double)def);
}

void db_audit(sqlite3 *db, long long user_id, const char *username,
              const char *action, const char *target, const char *detail,
              const char *ip)
{
    sqlite3_stmt *st = NULL;
    char ts[32];

    now_local_str(ts, sizeof(ts));
    if (sq_prepare(db, "INSERT INTO audit_logs(user_id,username,action,target,detail,ip,created_at)"
                       " VALUES(?,?,?,?,?,?,?)", &st) != 0) return;
    sq_bind_int(st, 1, user_id);
    sq_bind_text(st, 2, username ? username : "");
    sq_bind_text(st, 3, action ? action : "");
    sq_bind_text(st, 4, target ? target : "");
    sq_bind_text(st, 5, detail ? detail : "");
    sq_bind_text(st, 6, ip ? ip : "");
    sq_bind_text(st, 7, ts);
    sq_step(st);
    sq_finalize(st);
}

/* ------------------------------------------------------------------ */
/* 演示数据                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name;
    const char *major;
    int grade_year;
} seed_class;

typedef struct {
    const char *code;
    const char *name;
    double credit;
    int hours;
    const char *semester;
} seed_course;

static const seed_class SEED_CLASSES[3] = {
    { "计算机2101", "计算机科学与技术", 2021 },
    { "计算机2102", "计算机科学与技术", 2021 },
    { "软件2101",   "软件工程",         2021 }
};

static const seed_course SEED_COURSES[4] = {
    { "101", "高等数学A",    4.0, 64, "2024-2025-1" },
    { "102", "大学英语",      3.0, 48, "2024-2025-1" },
    { "201", "数据结构",      4.0, 64, "2024-2025-2" },
    { "202", "程序设计基础",  3.0, 48, "2024-2025-2" }
};

static const char *SEED_STUDENT_NAMES[30] = {
    "张伟", "王芳", "李娜", "刘洋", "陈静", "杨帆", "赵磊", "黄敏", "周涛", "吴倩",
    "徐强", "孙丽", "马超", "朱婷", "胡军", "郭燕", "何伟", "高翔", "林雪", "罗鹏",
    "郑爽", "谢东", "韩梅", "曹阳", "冯磊", "唐悦", "许峰", "邓超", "沈丹", "曾辉"
};

static const char *SEED_TEACHERS[3][3] = {
    { "T2001", "王建国", "计算机学院" },
    { "T2002", "李秀兰", "计算机学院" },
    { "T2003", "张明远", "软件学院" }
};

static long long insert_user(sqlite3 *db, const char *username, const char *plain,
                             const char *role, const char *real_name, int iters)
{
    char salt[PWHASH_SALT_HEX];
    char hash[PWHASH_HASH_HEX];
    char ts[32];
    sqlite3_stmt *st = NULL;
    long long id = -1;

    if (pwhash_create(plain, iters, salt, sizeof(salt), hash, sizeof(hash)) != 0)
        return -1;

    now_local_str(ts, sizeof(ts));
    if (sq_prepare(db, "INSERT INTO users(username,password_hash,pw_salt,pw_iters,"
                       "role,real_name,created_at) VALUES(?,?,?,?,?,?,?)", &st) != 0)
        return -1;
    sq_bind_text(st, 1, username);
    sq_bind_text(st, 2, hash);
    sq_bind_text(st, 3, salt);
    sq_bind_int(st, 4, iters);
    sq_bind_text(st, 5, role);
    sq_bind_text(st, 6, real_name);
    sq_bind_text(st, 7, ts);
    if (sq_step(st) == SQ_DONE) id = sq_last_insert_id(db);
    sq_finalize(st);
    return id;
}

static double round1(double v)
{
    return (double)((long long)(v * 10.0 + 0.5)) / 10.0;
}

int db_seed_demo(sqlite3 *db, const config_t *cfg)
{
    long long class_ids[3];
    long long teacher_ids[3];
    long long course_ids[3][4];
    sqlite3_stmt *st = NULL;
    char ts[32];
    int i, c, sindex;
    int rc = -1;

    now_local_str(ts, sizeof(ts));
    sq_exec(db, "BEGIN");

    /* 1. 班级 */
    for (i = 0; i < 3; i++) {
        if (sq_prepare(db, "INSERT INTO classes(name,major,grade_year) VALUES(?,?,?)", &st) != 0)
            goto rollback;
        sq_bind_text(st, 1, SEED_CLASSES[i].name);
        sq_bind_text(st, 2, SEED_CLASSES[i].major);
        sq_bind_int(st, 3, SEED_CLASSES[i].grade_year);
        if (sq_step(st) != SQ_DONE) { sq_finalize(st); goto rollback; }
        class_ids[i] = sq_last_insert_id(db);
        sq_finalize(st);
    }

    /* 2. 教师账号（每人负责一个班） */
    for (i = 0; i < 3; i++) {
        long long uid = insert_user(db, SEED_TEACHERS[i][0], "123456", "teacher",
                                    SEED_TEACHERS[i][1], cfg->pbkdf2_iters);
        if (uid < 0) goto rollback;
        if (sq_prepare(db, "INSERT INTO teachers(user_id,teacher_no,name,dept) VALUES(?,?,?,?)", &st) != 0)
            goto rollback;
        sq_bind_int(st, 1, uid);
        sq_bind_text(st, 2, SEED_TEACHERS[i][0]);
        sq_bind_text(st, 3, SEED_TEACHERS[i][1]);
        sq_bind_text(st, 4, SEED_TEACHERS[i][2]);
        if (sq_step(st) != SQ_DONE) { sq_finalize(st); goto rollback; }
        teacher_ids[i] = sq_last_insert_id(db);
        sq_finalize(st);
    }

    /* 3. 课程：每个班 4 门 */
    for (i = 0; i < 3; i++) {
        char prefix[8];
        if (i == 2) snprintf(prefix, sizeof(prefix), "SE1");
        else        snprintf(prefix, sizeof(prefix), "CS%d", i + 1);

        for (c = 0; c < 4; c++) {
            char code[32];
            snprintf(code, sizeof(code), "%s-%s", prefix, SEED_COURSES[c].code);
            if (sq_prepare(db, "INSERT INTO courses(code,name,credit,hours,semester,"
                               "teacher_id,class_id) VALUES(?,?,?,?,?,?,?)", &st) != 0)
                goto rollback;
            sq_bind_text(st, 1, code);
            sq_bind_text(st, 2, SEED_COURSES[c].name);
            sq_bind_double(st, 3, SEED_COURSES[c].credit);
            sq_bind_int(st, 4, SEED_COURSES[c].hours);
            sq_bind_text(st, 5, SEED_COURSES[c].semester);
            sq_bind_int(st, 6, teacher_ids[i]);
            sq_bind_int(st, 7, class_ids[i]);
            if (sq_step(st) != SQ_DONE) { sq_finalize(st); goto rollback; }
            course_ids[i][c] = sq_last_insert_id(db);
            sq_finalize(st);
        }
    }

    /* 4. 学生账号 + 选课 + 成绩 */
    for (sindex = 0; sindex < 30; sindex++) {
        int ci = sindex / 10;
        int seq = sindex % 10;
        char no[16];
        long long uid, sid;
        unsigned seed;

        snprintf(no, sizeof(no), "2021%02d%02d", ci + 1, seq + 1);

        uid = insert_user(db, no, "123456", "student",
                          SEED_STUDENT_NAMES[sindex], cfg->pbkdf2_iters);
        if (uid < 0) goto rollback;

        if (sq_prepare(db, "INSERT INTO students(user_id,student_no,name,class_id,phone,email)"
                           " VALUES(?,?,?,?,?,?)", &st) != 0) goto rollback;
        sq_bind_int(st, 1, uid);
        sq_bind_text(st, 2, no);
        sq_bind_text(st, 3, SEED_STUDENT_NAMES[sindex]);
        sq_bind_int(st, 4, class_ids[ci]);
        sq_bind_text(st, 5, "");
        sq_bind_text(st, 6, "");
        if (sq_step(st) != SQ_DONE) { sq_finalize(st); goto rollback; }
        sid = sq_last_insert_id(db);
        sq_finalize(st);

        seed = 20241204u + (unsigned)sindex * 977u;

        for (c = 0; c < 4; c++) {
            long long eid;
            double regular, final_s, total;

            /* 确定性伪随机：每次初始化结果一致，便于核对与复现 */
            seed = seed * 1103515245u + 12345u;
            regular = 62 + (double)((seed >> 16) % 38);          /* 62-99 */
            seed = seed * 1103515245u + 12345u;
            final_s = 46 + (double)((seed >> 16) % 54);          /* 46-99 */

            total = round1(regular * 0.3 + final_s * 0.7);

            if (sq_prepare(db, "INSERT INTO enrollments(student_id,course_id,semester)"
                               " VALUES(?,?,?)", &st) != 0) goto rollback;
            sq_bind_int(st, 1, sid);
            sq_bind_int(st, 2, course_ids[ci][c]);
            sq_bind_text(st, 3, SEED_COURSES[c].semester);
            if (sq_step(st) != SQ_DONE) { sq_finalize(st); goto rollback; }
            eid = sq_last_insert_id(db);
            sq_finalize(st);

            if (sq_prepare(db, "INSERT INTO grades(enrollment_id,attempt,regular_score,"
                               "midterm_score,final_score,total_score,entered_by,created_at)"
                               " VALUES(?,?,?,?,?,?,?,?)", &st) != 0) goto rollback;
            sq_bind_int(st, 1, eid);
            sq_bind_text(st, 2, "正常");
            sq_bind_double(st, 3, regular);
            sq_bind_double(st, 4, round1(regular * 0.5 + final_s * 0.5));
            sq_bind_double(st, 5, final_s);
            sq_bind_double(st, 6, total);
            sq_bind_null(st, 7);   /* 演示数据视为系统录入，不指向具体用户 */
            sq_bind_text(st, 8, ts);
            if (sq_step(st) != SQ_DONE) { sq_finalize(st); goto rollback; }
            sq_finalize(st);

            /* 不及格的学生有补考记录，原始成绩保留不覆盖 */
            if (total < 60.0) {
                double makeup = 60.0 + (double)((seed >> 8) % 15);
                if (sq_prepare(db, "INSERT INTO grades(enrollment_id,attempt,regular_score,"
                                   "midterm_score,final_score,total_score,entered_by,created_at)"
                                   " VALUES(?,?,?,?,?,?,?,?)", &st) != 0) goto rollback;
                sq_bind_int(st, 1, eid);
                sq_bind_text(st, 2, "补考");
                sq_bind_null(st, 3);
                sq_bind_null(st, 4);
                sq_bind_null(st, 5);
                sq_bind_double(st, 6, makeup);
                sq_bind_null(st, 7);   /* 演示数据视为系统录入，不指向具体用户 */
                sq_bind_text(st, 8, ts);
                if (sq_step(st) != SQ_DONE) { sq_finalize(st); goto rollback; }
                sq_finalize(st);
            }
        }
    }

    /* 5. 管理员账号 */
    if (insert_user(db, "admin", "admin123", "admin", "系统管理员",
                    cfg->pbkdf2_iters) < 0) goto rollback;

    sq_exec(db, "COMMIT");
    rc = 0;
    goto done;

rollback:
    /* 先取错误再回滚：回滚成功后 errmsg 会被重置为 "not an error" */
    fprintf(stderr, "[db] 演示数据写入失败: %s\n", sq_errmsg(db));
    sq_exec(db, "ROLLBACK");
done:
    return rc;
}
