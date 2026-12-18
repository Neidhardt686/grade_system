/* views_admin.c - 管理端：总览 / 账号 / 班级 / 课程 / 名册 / 日志 / 设置 */
#include "views.h"
#include "appctx.h"
#include "appdir.h"
#include "db.h"
#include "gpa.h"
#include "pwhash.h"
#include "strbuf.h"
#include "timestamp.h"
#include "xstr.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void redirect_msg(http_response *res, const char *path,
                         const char *key, const char *msg)
{
    char enc[256];
    char loc[512];

    url_encode(msg, enc, sizeof(enc));
    snprintf(loc, sizeof(loc), "%s?%s=%s", path, key, enc);
    http_res_redirect(res, loc);
}

/* 创建学生账号：users + students + 自动补选该班已开课程。
 *
 * 用一个事务包住三步，因为"账号建好了但学籍没建上"会留下一个
 * 无法登录也删不掉的孤儿账号（旧实现允许学号重复时才暴露这个问题）。
 * 学生加入班级后必须同时补选已有课程，否则教师名单里看不到他、
 * 学生自己也查不到任何课程。
 *
 * 成功返回新建的 user id；失败返回 -1 并把原因写入 err。 */
static long long create_student_account(sqlite3 *db, const config_t *cfg,
                                        const char *username, const char *password,
                                        const char *student_no, const char *name,
                                        long long class_id,
                                        char *err, size_t errcap)
{
    char salt[PWHASH_SALT_HEX];
    char hash[PWHASH_HASH_HEX];
    char ts[32];
    sqlite3_stmt *st = NULL;
    long long uid = -1, sid = -1;

    if (pwhash_create(password, cfg->pbkdf2_iters, salt, sizeof(salt),
                      hash, sizeof(hash)) != 0) {
        snprintf(err, errcap, "密码散列计算失败");
        return -1;
    }
    now_local_str(ts, sizeof(ts));

    sq_exec(db, "BEGIN");

    if (sq_prepare(db, "INSERT INTO users(username,password_hash,pw_salt,pw_iters,"
                       "role,real_name,status,created_at) VALUES(?,?,?,?,'student',?,1,?)",
                   &st) != 0) {
        sq_exec(db, "ROLLBACK");
        snprintf(err, errcap, "创建账号失败");
        return -1;
    }
    sq_bind_text(st, 1, username);
    sq_bind_text(st, 2, hash);
    sq_bind_text(st, 3, salt);
    sq_bind_int(st, 4, cfg->pbkdf2_iters);
    sq_bind_text(st, 5, name);
    sq_bind_text(st, 6, ts);
    if (sq_step(st) != SQ_DONE) {
        sq_finalize(st);
        sq_exec(db, "ROLLBACK");
        snprintf(err, errcap, "登录账号 %s 已存在", username);
        return -1;
    }
    uid = sq_last_insert_id(db);
    sq_finalize(st);

    if (sq_prepare(db, "INSERT INTO students(user_id,student_no,name,class_id,phone,email)"
                       " VALUES(?,?,?,?,'','')", &st) != 0) {
        sq_exec(db, "ROLLBACK");
        snprintf(err, errcap, "学籍创建失败");
        return -1;
    }
    sq_bind_int(st, 1, uid);
    sq_bind_text(st, 2, student_no);
    sq_bind_text(st, 3, name);
    sq_bind_int(st, 4, class_id);
    if (sq_step(st) != SQ_DONE) {
        sq_finalize(st);
        sq_exec(db, "ROLLBACK");
        snprintf(err, errcap, "学号 %s 已存在，请换一个", student_no);
        return -1;
    }
    sid = sq_last_insert_id(db);
    sq_finalize(st);

    /* 补选该教学班已开的所有课程（INSERT OR IGNORE 防重复） */
    if (sq_prepare(db, "INSERT OR IGNORE INTO enrollments(student_id,course_id,semester) "
                       "SELECT ?, c.id, c.semester FROM courses c WHERE c.class_id = ?", &st) == 0) {
        sq_bind_int(st, 1, sid);
        sq_bind_int(st, 2, class_id);
        sq_step(st);
        sq_finalize(st);
    }

    sq_exec(db, "COMMIT");
    return uid;
}

/* ------------------------------------------------------------------ */
/* 总览                                                                */
/* ------------------------------------------------------------------ */
void handle_admin_home(const app_ctx *app, const session_user *u,
                       http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    strbuf sb;
    char buf[64];
    sqlite3_stmt *q = NULL;

    (void)req;
    sb_init(&sb);
    view_doc_begin(&sb, "总览", u, "/admin");

    sb_add(&sb, "<div class=\"cards\">");
    snprintf(buf, sizeof(buf), "%lld", db_scalar(db, "SELECT COUNT(*) FROM students", 0));
    view_stat_card_unit(&sb, "在校学生", buf, "人", "全部在册");
    snprintf(buf, sizeof(buf), "%lld", db_scalar(db, "SELECT COUNT(*) FROM teachers", 0));
    view_stat_card_unit(&sb, "任课教师", buf, "人", "当前在职");
    snprintf(buf, sizeof(buf), "%lld", db_scalar(db, "SELECT COUNT(*) FROM classes", 0));
    view_stat_card_unit(&sb, "班级", buf, "个", "已建班级");
    snprintf(buf, sizeof(buf), "%lld", db_scalar(db, "SELECT COUNT(*) FROM courses", 0));
    view_stat_card_unit(&sb, "开课记录", buf, "门次", "全部学期");
    snprintf(buf, sizeof(buf), "%lld", db_scalar(db, "SELECT COUNT(*) FROM grades", 0));
    view_stat_card_unit(&sb, "成绩记录", buf, "条", "含补考 / 重修");
    sb_add(&sb, "</div>");

    /* 成绩完整性：有多少选课记录还没有成绩 */
    {
        long long missing = db_scalar(db,
            "SELECT COUNT(*) FROM enrollments e WHERE NOT EXISTS "
            "(SELECT 1 FROM grades g WHERE g.enrollment_id=e.id)", 0);
        long long total = db_scalar(db, "SELECT COUNT(*) FROM enrollments", 0);
        sb_add(&sb, "<div class=\"card\"><h2>成绩录入进度</h2>");
        if (total > 0) {
            double pct = (double)(total - missing) * 100.0 / (double)total;
            char pb[1024];
            snprintf(pb, sizeof(pb),
                "<div class=\"muted\" style=\"margin-bottom:8px\">%lld / %lld 条选课记录已录入成绩（%.1f%%）</div>"
                "<div style=\"background:var(--paper-2);border:1px solid var(--line);"
                "border-radius:999px;height:16px;overflow:hidden\">"
                "<div style=\"width:%.1f%%;height:100%%;background:var(--secondary)\"></div></div>",
                total - missing, total, pct, pct);
            sb_add(&sb, pb);
        } else {
            sb_add(&sb, "<div class=\"muted\">暂无选课记录</div>");
        }
        sb_add(&sb, "</div>");
    }

    /* 各班级平均绩点概览 */
    {
        student_stat *arr = NULL;
        int n = 0, i;
        if (gpa_compute_all(db, &arr, &n) == 0 && n > 0) {
            sb_add(&sb, "<div class=\"card\"><h2>班级学业概况<small>按加权 GPA 平均</small></h2>");
            sb_add(&sb, "<table><thead><tr><th>班级</th><th>专业</th>"
                        "<th class=\"num\">人数</th><th class=\"num\">平均 GPA</th>"
                        "<th class=\"num\">不及格课程数</th></tr></thead><tbody>");

            /* 按班级聚合（班级数很少，直接两重循环） */
            {
                int used[256];
                int uc = 0;
                for (i = 0; i < n; i++) {
                    int seen = 0, j, k;
                    for (k = 0; k < uc; k++) if (used[k] == i) { seen = 1; break; }
                    if (seen) continue;
                    {
                        double sum = 0.0;
                        int cnt = 0, fails = 0;
                        for (j = i; j < n; j++) {
                            if (arr[j].class_id == arr[i].class_id) {
                                sum += arr[j].gpa;
                                cnt++;
                                fails += arr[j].fail_count;
                                if (uc < 256) used[uc++] = j;
                            }
                        }
                        sb_add(&sb, "<tr><td>");
                        sb_addesc(&sb, arr[i].class_name);
                        sb_add(&sb, "</td><td>");
                        sb_addesc(&sb, arr[i].major);
                        sb_add(&sb, "</td><td class=\"num\">");
                        sb_addint(&sb, cnt);
                        sb_add(&sb, "</td><td class=\"num\">");
                        sb_addf1(&sb, cnt > 0 ? sum / cnt : 0.0);
                        sb_add(&sb, "</td><td class=\"num\">");
                        sb_addint(&sb, fails);
                        sb_add(&sb, "</td></tr>");
                    }
                }
            }
            sb_add(&sb, "</tbody></table></div>");
        }
        free(arr);
    }

    /* 最近操作 */
    sb_add(&sb, "<div class=\"card\"><h2>最近操作</h2><table><thead><tr>"
                "<th>时间</th><th>操作人</th><th>动作</th><th>对象</th><th>详情</th>"
                "</tr></thead><tbody>");
    if (sq_prepare(db, "SELECT created_at,username,action,target,detail FROM audit_logs "
                       "ORDER BY id DESC LIMIT 8", &q) == 0) {
        int rows = 0;
        while (sq_step(q) == SQ_ROW) {
            rows++;
            sb_add(&sb, "<tr><td class=\"mono muted\">");
            sb_addesc(&sb, sq_col_text(q, 0));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 3));
            sb_add(&sb, "</td><td class=\"muted\">");
            sb_addesc(&sb, sq_col_text(q, 4));
            sb_add(&sb, "</td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"5\" class=\"muted\" style=\"padding:20px;text-align:center\">"
                        "暂无操作记录</td></tr>");
        }
        sq_finalize(q);
    }
    sb_add(&sb, "</tbody></table></div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

/* ------------------------------------------------------------------ */
/* 账号管理                                                            */
/* ------------------------------------------------------------------ */
void handle_admin_users(const app_ctx *app, const session_user *u,
                        http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    strbuf sb;
    sqlite3_stmt *q = NULL;
    sqlite3_stmt *cq = NULL;

    sb_init(&sb);
    view_doc_begin(&sb, "账号管理", u, "/admin/users");
    view_flash_from_query(&sb, req);

    /* 新建账号 */
    sb_add(&sb, "<div class=\"card\"><h2>新建账号</h2>"
                "<form method=\"post\" action=\"/admin/users/create\">");
    view_hidden_csrf(&sb, u->csrf);
    sb_add(&sb, "<div class=\"row\">"
        "<div style=\"width:130px\"><label>角色</label>"
        "<select name=\"role\">"
        "<option value=\"student\">学生</option>"
        "<option value=\"teacher\">教师</option>"
        "<option value=\"admin\">管理员</option>"
        "</select></div>"
        "<div style=\"width:170px\"><label>登录账号</label>"
        "<input type=\"text\" name=\"username\" maxlength=\"64\" required></div>"
        "<div style=\"width:150px\"><label>姓名</label>"
        "<input type=\"text\" name=\"real_name\" maxlength=\"64\" required></div>"
        "<div style=\"width:150px\"><label>学号 / 工号</label>"
        "<input type=\"text\" name=\"ext_no\" maxlength=\"32\"></div>"
        "<div style=\"width:170px\"><label>所属班级（学生必填）</label><select name=\"class_id\">"
        "<option value=\"0\">—</option>");

    if (sq_prepare(db, "SELECT id,name FROM classes ORDER BY name", &cq) == 0) {
        while (sq_step(cq) == SQ_ROW) {
            sb_add(&sb, "<option value=\"");
            sb_addint(&sb, sq_col_int64(cq, 0));
            sb_add(&sb, "\">");
            sb_addesc(&sb, sq_col_text(cq, 1));
            sb_add(&sb, "</option>");
        }
        sq_finalize(cq);
    }
    sb_add(&sb, "</select></div>"
        "<div style=\"width:140px\"><label>初始密码</label>"
        "<input type=\"text\" name=\"password\" value=\"123456\" maxlength=\"64\"></div>"
        "<div><button class=\"btn\" type=\"submit\">创建</button></div>"
        "</div>"
        "<div class=\"muted\" style=\"margin-top:10px\">"
        "学生必须选择班级；不填学号/工号时默认使用登录账号。初始密码建议首次登录后自行修改。</div>"
        "</form></div>");

    /* 账号列表 */
    sb_add(&sb, "<div class=\"card\"><h2>账号列表</h2>");
    if (sq_prepare(db,
        "SELECT u.id,u.username,u.real_name,u.role,u.status,u.created_at,"
        " IFNULL(s.student_no,''), IFNULL(t.teacher_no,''), IFNULL(cl.name,'') "
        "FROM users u "
        "LEFT JOIN students s ON s.user_id=u.id "
        "LEFT JOIN classes cl ON cl.id=s.class_id "
        "LEFT JOIN teachers t ON t.user_id=u.id "
        "ORDER BY CASE u.role WHEN 'admin' THEN 0 WHEN 'teacher' THEN 1 ELSE 2 END, u.username",
        &q) != 0) {
        view_alert(&sb, 2, "读取账号失败。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    sb_add(&sb, "<table><thead><tr><th>账号</th><th>姓名</th><th>角色</th>"
                "<th>学号/工号</th><th>班级</th><th>状态</th><th>创建时间</th><th>操作</th>"
                "</tr></thead><tbody>");

    while (sq_step(q) == SQ_ROW) {
        long long uid = sq_col_int64(q, 0);
        const char *role = sq_col_text(q, 3);
        int status = sq_col_int(q, 4);
        const char *role_cn = strcmp(role, "admin") == 0 ? "管理员"
                            : strcmp(role, "teacher") == 0 ? "教师" : "学生";
        const char *ext = sq_col_text(q, 6)[0] ? sq_col_text(q, 6) : sq_col_text(q, 7);
        char action_url[64];

        sb_add(&sb, "<tr><td class=\"mono\">");
        sb_addesc(&sb, sq_col_text(q, 1));
        sb_add(&sb, "</td><td>");
        sb_addesc(&sb, sq_col_text(q, 2));
        sb_add(&sb, "</td><td>");
        sb_addesc(&sb, role_cn);
        sb_add(&sb, "</td><td class=\"mono\">");
        sb_addesc(&sb, ext);
        sb_add(&sb, "</td><td>");
        sb_addesc(&sb, sq_col_text(q, 8));
        sb_add(&sb, "</td><td>");
        sb_add(&sb, status == 1 ? "<span class=\"badge b-ok\">启用</span>"
                                : "<span class=\"badge b-bad\">停用</span>");
        sb_add(&sb, "</td><td class=\"muted mono\">");
        sb_addesc(&sb, sq_col_text(q, 5));
        sb_add(&sb, "</td><td>");

        if (uid == u->user_id) {
            sb_add(&sb, "<span class=\"muted\">当前登录账号</span>");
        } else {
            /* 重置密码：一次性确认用 input */
            snprintf(action_url, sizeof(action_url), "/admin/users/reset");
            sb_add(&sb, "<form method=\"post\" action=\"");
            sb_addesc_attr(&sb, action_url);
            sb_add(&sb, "\" style=\"display:inline\">");
            view_hidden_csrf(&sb, u->csrf);
            sb_add(&sb, "<input type=\"hidden\" name=\"uid\" value=\"");
            sb_addint(&sb, uid);
            sb_add(&sb, "\"><button class=\"btn sm ghost\" type=\"submit\">重置密码</button></form> ");

            snprintf(action_url, sizeof(action_url), "/admin/users/delete");
            sb_add(&sb, "<form method=\"post\" action=\"");
            sb_addesc_attr(&sb, action_url);
            sb_add(&sb, "\" style=\"display:inline\" "
                        "onsubmit=\"return confirm('确定删除该账号？其成绩记录将一并删除，且不可恢复。')\">");
            view_hidden_csrf(&sb, u->csrf);
            sb_add(&sb, "<input type=\"hidden\" name=\"uid\" value=\"");
            sb_addint(&sb, uid);
            sb_add(&sb, "\"><button class=\"btn sm danger\" type=\"submit\">删除</button></form>");
        }
        sb_add(&sb, "</td></tr>");
    }
    sq_finalize(q);

    sb_add(&sb, "</tbody></table></div>");
    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_admin_user_create(const app_ctx *app, const session_user *u,
                              http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    char role[16], username[72], real_name[72], ext_no[40], password[80], cls[24];
    long long class_id = 0;
    char salt[PWHASH_SALT_HEX];
    char hash[PWHASH_HASH_HEX];
    char ts[32];
    sqlite3_stmt *st = NULL;
    long long uid = -1;

    if (!http_form_field(req, "role", role, sizeof(role))) role[0] = '\0';
    if (!http_form_field(req, "username", username, sizeof(username))) username[0] = '\0';
    if (!http_form_field(req, "real_name", real_name, sizeof(real_name))) real_name[0] = '\0';
    if (!http_form_field(req, "ext_no", ext_no, sizeof(ext_no))) ext_no[0] = '\0';
    if (!http_form_field(req, "password", password, sizeof(password))) password[0] = '\0';
    if (!http_form_field(req, "class_id", cls, sizeof(cls))) cls[0] = '\0';
    class_id = parse_id(cls);
    str_trim(username);
    str_trim(real_name);
    str_trim(ext_no);

    if (!username[0] || !real_name[0]) {
        redirect_msg(res, "/admin/users", "err", "账号和姓名不能为空");
        return;
    }
    if (strlen(password) < 6) {
        redirect_msg(res, "/admin/users", "err", "初始密码至少 6 位");
        return;
    }
    if (strcmp(role, "student") == 0 && class_id < 0) {
        redirect_msg(res, "/admin/users", "err", "学生必须指定所属班级");
        return;
    }
    if (strcmp(role, "admin") != 0 && strcmp(role, "teacher") != 0 && strcmp(role, "student") != 0) {
        redirect_msg(res, "/admin/users", "err", "角色无效");
        return;
    }

    /* 学生账号走统一创建函数：带事务，并自动补选本班已开课程 */
    if (strcmp(role, "student") == 0) {
        char errbuf[192];
        if (!ext_no[0]) snprintf(ext_no, sizeof(ext_no), "%s", username);
        if (create_student_account(db, &app->cfg, username, password,
                                   ext_no, real_name, class_id,
                                   errbuf, sizeof(errbuf)) < 0) {
            redirect_msg(res, "/admin/users", "err", errbuf);
            return;
        }
        db_audit(db, u->user_id, u->username, "创建账号", username, role, req->ip);
        redirect_msg(res, "/admin/users", "ok", "账号创建成功");
        return;
    }

    /* 教师与管理员只有一张主表，直接插入 */
    if (pwhash_create(password, app->cfg.pbkdf2_iters, salt, sizeof(salt),
                      hash, sizeof(hash)) != 0) {
        redirect_msg(res, "/admin/users", "err", "创建失败（随机数不可用）");
        return;
    }
    now_local_str(ts, sizeof(ts));

    if (sq_prepare(db, "INSERT INTO users(username,password_hash,pw_salt,pw_iters,role,"
                       "real_name,status,created_at) VALUES(?,?,?,?,?,?,1,?)", &st) != 0) {
        redirect_msg(res, "/admin/users", "err", "创建失败");
        return;
    }
    sq_bind_text(st, 1, username);
    sq_bind_text(st, 2, hash);
    sq_bind_text(st, 3, salt);
    sq_bind_int(st, 4, app->cfg.pbkdf2_iters);
    sq_bind_text(st, 5, role);
    sq_bind_text(st, 6, real_name);
    sq_bind_text(st, 7, ts);
    if (sq_step(st) != SQ_DONE) {
        sq_finalize(st);
        redirect_msg(res, "/admin/users", "err", "账号已存在，请换一个登录账号");
        return;
    }
    uid = sq_last_insert_id(db);
    sq_finalize(st);

    if (strcmp(role, "teacher") == 0) {
        if (!ext_no[0]) snprintf(ext_no, sizeof(ext_no), "%s", username);
        if (sq_prepare(db, "INSERT INTO teachers(user_id,teacher_no,name,dept) VALUES(?,?,?,'')", &st) != 0) {
            redirect_msg(res, "/admin/users", "err", "教师档案创建失败");
            return;
        }
        sq_bind_int(st, 1, uid);
        sq_bind_text(st, 2, ext_no);
        sq_bind_text(st, 3, real_name);
        if (sq_step(st) != SQ_DONE) {
            sq_finalize(st);
            /* 工号重复：把刚建的账号撤掉，避免留下无法使用的孤儿账号 */
            if (sq_prepare(db, "DELETE FROM users WHERE id=?", &st) == 0) {
                sq_bind_int(st, 1, uid);
                sq_step(st);
                sq_finalize(st);
            }
            redirect_msg(res, "/admin/users", "err", "工号已存在，请换一个");
            return;
        }
        sq_finalize(st);
    }

    db_audit(db, u->user_id, u->username, "创建账号", username, role, req->ip);
    redirect_msg(res, "/admin/users", "ok", "账号创建成功");
}

void handle_admin_user_delete(const app_ctx *app, const session_user *u,
                              http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    char v[24];
    long long uid;
    sqlite3_stmt *st = NULL;
    long long admins;

    if (!http_form_field(req, "uid", v, sizeof(v)) || (uid = parse_id(v)) < 0) {
        redirect_msg(res, "/admin/users", "err", "参数错误");
        return;
    }
    if (uid == u->user_id) {
        redirect_msg(res, "/admin/users", "err", "不能删除当前登录的账号");
        return;
    }

    admins = db_scalar(db, "SELECT COUNT(*) FROM users WHERE role='admin'", 0);
    /* 保护最后一个管理员：不允许把管理员删空 */
    if (sq_prepare(db, "SELECT COUNT(*) FROM users WHERE role='admin' AND id=?", &st) == 0) {
        sq_bind_int(st, 1, uid);
        if (sq_step(st) == SQ_ROW && sq_col_int(st, 0) == 1 && admins <= 1) {
            sq_finalize(st);
            redirect_msg(res, "/admin/users", "err", "系统至少要保留一个管理员账号");
            return;
        }
        sq_finalize(st);
    }

    if (sq_prepare(db, "DELETE FROM users WHERE id=?", &st) != 0) {
        redirect_msg(res, "/admin/users", "err", "删除失败");
        return;
    }
    sq_bind_int(st, 1, uid);
    sq_step(st);
    sq_finalize(st);

    db_audit(db, u->user_id, u->username, "删除账号", v, "", req->ip);
    redirect_msg(res, "/admin/users", "ok", "账号已删除");
}

void handle_admin_user_reset(const app_ctx *app, const session_user *u,
                             http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    char v[24];
    long long uid;
    char salt[PWHASH_SALT_HEX];
    char hash[PWHASH_HASH_HEX];
    sqlite3_stmt *st = NULL;

    if (!http_form_field(req, "uid", v, sizeof(v)) || (uid = parse_id(v)) < 0) {
        redirect_msg(res, "/admin/users", "err", "参数错误");
        return;
    }
    if (pwhash_create("123456", app->cfg.pbkdf2_iters, salt, sizeof(salt),
                      hash, sizeof(hash)) != 0) {
        redirect_msg(res, "/admin/users", "err", "重置失败");
        return;
    }

    if (sq_prepare(db, "UPDATE users SET password_hash=?,pw_salt=?,pw_iters=? WHERE id=?", &st) != 0) {
        redirect_msg(res, "/admin/users", "err", "重置失败");
        return;
    }
    sq_bind_text(st, 1, hash);
    sq_bind_text(st, 2, salt);
    sq_bind_int(st, 3, app->cfg.pbkdf2_iters);
    sq_bind_int(st, 4, uid);
    sq_step(st);
    sq_finalize(st);

    /* 让该用户已登录的会话失效 */
    if (sq_prepare(db, "DELETE FROM sessions WHERE user_id=?", &st) == 0) {
        sq_bind_int(st, 1, uid);
        sq_step(st);
        sq_finalize(st);
    }

    db_audit(db, u->user_id, u->username, "重置密码", v, "", req->ip);
    redirect_msg(res, "/admin/users", "ok", "密码已重置为 123456");
}

/* ------------------------------------------------------------------ */
/* 班级管理                                                            */
/* ------------------------------------------------------------------ */
void handle_admin_classes(const app_ctx *app, const session_user *u,
                          http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    strbuf sb;
    sqlite3_stmt *q = NULL;

    sb_init(&sb);
    view_doc_begin(&sb, "班级管理", u, "/admin/classes");
    view_flash_from_query(&sb, req);

    sb_add(&sb, "<div class=\"card\"><h2>新建班级</h2>"
                "<form method=\"post\" action=\"/admin/classes/create\">");
    view_hidden_csrf(&sb, u->csrf);
    sb_add(&sb, "<div class=\"row\">"
        "<div style=\"width:200px\"><label>班级名称</label>"
        "<input type=\"text\" name=\"name\" maxlength=\"64\" placeholder=\"如 计算机2103\" required></div>"
        "<div style=\"width:240px\"><label>所属专业</label>"
        "<input type=\"text\" name=\"major\" maxlength=\"64\" placeholder=\"如 计算机科学与技术\" required></div>"
        "<div style=\"width:120px\"><label>年级</label>"
        "<input type=\"number\" name=\"grade_year\" min=\"1990\" max=\"2100\" value=\"2021\" required></div>"
        "<div><button class=\"btn\" type=\"submit\">创建班级</button></div>"
        "</div></form></div>");

    sb_add(&sb, "<div class=\"card\"><h2>班级列表</h2>");
    if (sq_prepare(db, "SELECT c.id,c.name,c.major,c.grade_year,"
                       " (SELECT COUNT(*) FROM students s WHERE s.class_id=c.id) "
                       "FROM classes c ORDER BY c.grade_year DESC, c.name", &q) != 0) {
        view_alert(&sb, 2, "读取失败。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    sb_add(&sb, "<table><thead><tr><th>班级</th><th>专业</th>"
                "<th class=\"num\">年级</th><th class=\"num\">学生数</th><th>操作</th>"
                "</tr></thead><tbody>");
    {
        int rows = 0;
        while (sq_step(q) == SQ_ROW) {
            long long cid = sq_col_int64(q, 0);
            char href[64];

            rows++;
            snprintf(href, sizeof(href), "/admin/classes/%lld", cid);
            sb_add(&sb, "<tr><td><a class=\"link\" href=\"");
            sb_addesc_attr(&sb, href);
            sb_add(&sb, "\">");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</a></td><td>");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 3));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 4));
            sb_add(&sb, "</td><td><a class=\"btn sm ghost\" href=\"");
            sb_addesc_attr(&sb, href);
            sb_add(&sb, "\">查看学生</a></td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"5\" class=\"muted\" style=\"padding:20px;text-align:center\">"
                        "暂无班级</td></tr>");
        }
    }
    sq_finalize(q);
    sb_add(&sb, "</tbody></table></div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_admin_class_create(const app_ctx *app, const session_user *u,
                               http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    char name[72], major[72], gy[16];
    long grade_year;
    sqlite3_stmt *st = NULL;

    if (!http_form_field(req, "name", name, sizeof(name))) name[0] = '\0';
    if (!http_form_field(req, "major", major, sizeof(major))) major[0] = '\0';
    if (!http_form_field(req, "grade_year", gy, sizeof(gy))) gy[0] = '\0';
    str_trim(name);
    str_trim(major);
    grade_year = parse_id(gy);

    if (!name[0] || !major[0] || grade_year < 1990 || grade_year > 2100) {
        redirect_msg(res, "/admin/classes", "err", "请填写完整的班级名称、专业和年级");
        return;
    }

    if (sq_prepare(db, "INSERT INTO classes(name,major,grade_year) VALUES(?,?,?)", &st) != 0) {
        redirect_msg(res, "/admin/classes", "err", "创建失败");
        return;
    }
    sq_bind_text(st, 1, name);
    sq_bind_text(st, 2, major);
    sq_bind_int(st, 3, grade_year);
    if (sq_step(st) != SQ_DONE) {
        sq_finalize(st);
        redirect_msg(res, "/admin/classes", "err", "班级名称已存在");
        return;
    }
    {
        long long new_id = sq_last_insert_id(db);
        sq_finalize(st);

        db_audit(db, u->user_id, u->username, "创建班级", name, major, req->ip);

        /* 直接落到新班级的详情页：建完班下一步必然是往里加学生 */
        {
            char path[320], enc[192];
            url_encode("班级创建成功，可在本页直接添加学生", enc, sizeof(enc));
            snprintf(path, sizeof(path), "/admin/classes/%lld?ok=%s", new_id, enc);
            http_res_redirect(res, path);
        }
    }
}

/* ------------------------------------------------------------------ */
/* 班级详情：本班学生 + 本班课程 + 添加学生                            */
/* ------------------------------------------------------------------ */
void handle_admin_class_detail(const app_ctx *app, const session_user *u,
                               http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long cid = parse_id(http_path_param(req, "id"));
    strbuf sb;
    sqlite3_stmt *q = NULL;
    char cname[96] = "", major[96] = "";
    long grade_year = 0;
    int found = 0;
    char buf[96];
    long long stat_students = 0, stat_courses = 0, stat_graded = 0, stat_expected = 0;

    sb_init(&sb);

    if (cid < 0) {
        view_doc_begin_nav(&sb, "班级详情", u, "/admin/classes",
                           "/admin/classes", "班级管理");
        view_alert(&sb, 2, "班级参数不正确。");
        view_doc_end(&sb);
        http_res_html(res, 404, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    if (sq_prepare(db, "SELECT name,major,grade_year FROM classes WHERE id=?", &q) == 0) {
        sq_bind_int(q, 1, cid);
        if (sq_step(q) == SQ_ROW) {
            snprintf(cname, sizeof(cname), "%s", sq_col_text(q, 0));
            snprintf(major, sizeof(major), "%s", sq_col_text(q, 1));
            grade_year = sq_col_int(q, 2);
            found = 1;
        }
        sq_finalize(q);
    }

    if (!found) {
        view_doc_begin_nav(&sb, "班级详情", u, "/admin/classes",
                           "/admin/classes", "班级管理");
        view_alert(&sb, 2, "该班级不存在，可能已被删除。");
        view_doc_end(&sb);
        http_res_html(res, 404, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    view_doc_begin_nav(&sb, cname, u, "/admin/classes", "/admin/classes", "班级管理");
    view_flash_from_query(&sb, req);

    /* 概况 */
    sb_add(&sb, "<div class=\"card\"><h2>");
    sb_addesc(&sb, cname);
    sb_add(&sb, "<small>");
    sb_addesc(&sb, major);
    sb_add(&sb, " · ");
    sb_addint(&sb, grade_year);
    sb_add(&sb, " 级</small></h2><div class=\"cards\">");

    {
        sqlite3_stmt *s = NULL;

        if (sq_prepare(db, "SELECT COUNT(*) FROM students WHERE class_id=?", &s) == 0) {
            sq_bind_int(s, 1, cid);
            if (sq_step(s) == SQ_ROW) stat_students = sq_col_int64(s, 0);
            sq_finalize(s);
        }
        if (sq_prepare(db, "SELECT COUNT(*) FROM courses WHERE class_id=?", &s) == 0) {
            sq_bind_int(s, 1, cid);
            if (sq_step(s) == SQ_ROW) stat_courses = sq_col_int64(s, 0);
            sq_finalize(s);
        }
        if (sq_prepare(db, "SELECT COUNT(*) FROM enrollments e JOIN courses c ON c.id=e.course_id "
                           "WHERE c.class_id=?", &s) == 0) {
            sq_bind_int(s, 1, cid);
            if (sq_step(s) == SQ_ROW) stat_expected = sq_col_int64(s, 0);
            sq_finalize(s);
        }
        if (sq_prepare(db, "SELECT COUNT(*) FROM enrollments e JOIN courses c ON c.id=e.course_id "
                           "WHERE c.class_id=? AND EXISTS "
                           "(SELECT 1 FROM grades g WHERE g.enrollment_id=e.id)", &s) == 0) {
            sq_bind_int(s, 1, cid);
            if (sq_step(s) == SQ_ROW) stat_graded = sq_col_int64(s, 0);
            sq_finalize(s);
        }

        snprintf(buf, sizeof(buf), "%lld", stat_students);
        view_stat_card_unit(&sb, "本班学生", buf, "人", "在册学生");
        snprintf(buf, sizeof(buf), "%lld", stat_courses);
        view_stat_card_unit(&sb, "本班课程", buf, "门次", "本班开课");
        snprintf(buf, sizeof(buf), "%lld / %lld", stat_graded, stat_expected);
        view_stat_card(&sb, "已录成绩", buf, "条 / 应录条数");
    }
    sb_add(&sb, "</div></div>");

    /* 添加学生 */
    sb_add(&sb, "<div class=\"card\"><h2>添加学生到本班</h2>"
                "<form method=\"post\" action=\"");
    {
        char act[64];
        snprintf(act, sizeof(act), "/admin/classes/%lld/students", cid);
        sb_addesc_attr(&sb, act);
    }
    sb_add(&sb, "\">");
    view_hidden_csrf(&sb, u->csrf);
    sb_add(&sb, "<div class=\"row\">"
        "<div style=\"width:170px\"><label>学号</label>"
        "<input type=\"text\" name=\"student_no\" maxlength=\"32\" placeholder=\"如 20210131\" required></div>"
        "<div style=\"width:150px\"><label>姓名</label>"
        "<input type=\"text\" name=\"name\" maxlength=\"64\" required></div>"
        "<div style=\"width:180px\"><label>登录账号（留空沿用学号）</label>"
        "<input type=\"text\" name=\"username\" maxlength=\"64\" placeholder=\"不填即用学号登录\"></div>"
        "<div style=\"width:140px\"><label>初始密码</label>"
        "<input type=\"text\" name=\"password\" value=\"123456\" maxlength=\"64\"></div>"
        "<div><button class=\"btn\" type=\"submit\">添加</button></div>"
        "</div>"
        "<div class=\"muted\" style=\"margin-top:10px\">"
        "添加后会自动把该生加入本班已开全部课程的选课名单，任课教师即可看到并录入成绩。"
        "初始密码建议学生首次登录后自行修改。</div></form></div>");

    /* 学生列表 */
    sb_add(&sb, "<div class=\"card\"><h2>本班学生<small>共 ");
    sb_addint(&sb, (int)stat_students);
    sb_add(&sb, " 人</small></h2>");

    if (sq_prepare(db,
        "SELECT s.student_no, s.name, u.username, s.phone, u.status,"
        " (SELECT COUNT(*) FROM enrollments e WHERE e.student_id=s.id),"
        " (SELECT COUNT(*) FROM enrollments e JOIN grades g ON g.enrollment_id=e.id"
        "   WHERE e.student_id=s.id) "
        "FROM students s JOIN users u ON u.id=s.user_id "
        "WHERE s.class_id=? ORDER BY s.student_no", &q) != 0) {
        view_alert(&sb, 2, "读取本班学生失败。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }
    sq_bind_int(q, 1, cid);

    sb_add(&sb, "<table><thead><tr><th>学号</th><th>姓名</th><th>登录账号</th>"
                "<th>联系电话</th><th class=\"num\">选课数</th>"
                "<th class=\"num\">已录成绩</th><th>状态</th>"
                "</tr></thead><tbody>");
    {
        int rows = 0;
        while (sq_step(q) == SQ_ROW) {
            rows++;
            sb_add(&sb, "<tr><td class=\"mono\">");
            sb_addesc(&sb, sq_col_text(q, 0));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</td><td class=\"mono\">");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</td><td class=\"muted\">");
            sb_addesc(&sb, sq_col_text(q, 3));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 5));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 6));
            sb_add(&sb, "</td><td>");
            sb_add(&sb, sq_col_int(q, 4) == 1 ? "<span class=\"badge b-ok\">启用</span>"
                                              : "<span class=\"badge b-bad\">停用</span>");
            sb_add(&sb, "</td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"7\" class=\"muted\" style=\"padding:24px;text-align:center\">"
                        "本班还没有学生，用上面的表单添加第一个</td></tr>");
        }
    }
    sq_finalize(q);
    sb_add(&sb, "</tbody></table>"
                "<div class=\"muted\" style=\"margin-top:12px\">"
                "重置密码、停用或删除账号请到 <a class=\"link\" href=\"/admin/users\">账号管理</a>。</div>"
                "</div>");

    /* 本班课程 */
    sb_add(&sb, "<div class=\"card\"><h2>本班开课</h2>");
    if (sq_prepare(db,
        "SELECT c.code, c.name, c.semester, IFNULL(t.name,'—'), c.credit,"
        " (SELECT COUNT(*) FROM enrollments e WHERE e.course_id=c.id),"
        " (SELECT COUNT(DISTINCT e.id) FROM enrollments e JOIN grades g ON g.enrollment_id=e.id"
        "   WHERE e.course_id=c.id) "
        "FROM courses c LEFT JOIN teachers t ON t.id=c.teacher_id "
        "WHERE c.class_id=? ORDER BY c.semester, c.name", &q) != 0) {
        view_alert(&sb, 2, "读取本班课程失败。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }
    sq_bind_int(q, 1, cid);

    sb_add(&sb, "<table><thead><tr><th>代码</th><th>课程名称</th><th>学期</th>"
                "<th>任课教师</th><th class=\"num\">学分</th>"
                "<th class=\"num\">选课人数</th><th class=\"num\">已录成绩</th>"
                "</tr></thead><tbody>");
    {
        int rows = 0;
        while (sq_step(q) == SQ_ROW) {
            rows++;
            sb_add(&sb, "<tr><td class=\"mono\">");
            sb_addesc(&sb, sq_col_text(q, 0));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 3));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addf1(&sb, sq_col_double(q, 4));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 5));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 6));
            sb_add(&sb, "</td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"7\" class=\"muted\" style=\"padding:20px;text-align:center\">"
                        "本班还没有开课记录，请到"
                        " <a class=\"link\" href=\"/admin/courses\">课程管理</a> 新增</td></tr>");
        }
    }
    sq_finalize(q);
    sb_add(&sb, "</tbody></table></div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_admin_class_student_create(const app_ctx *app, const session_user *u,
                                       http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long cid = parse_id(http_path_param(req, "id"));
    char student_no[40], name[72], username[72], password[80];
    char errbuf[192];
    char path[96];

    snprintf(path, sizeof(path), "/admin/classes/%lld", cid >= 0 ? cid : 0);

    if (cid < 0) {
        redirect_msg(res, "/admin/classes", "err", "班级参数不正确");
        return;
    }
    /* 必须是真实存在的班级，否则外键会静默失败。
     * 注意不能用 db_scalar——它不接受参数绑定，带 ? 会直接查不到行。 */
    {
        sqlite3_stmt *s = NULL;
        int exists = 0;
        if (sq_prepare(db, "SELECT COUNT(*) FROM classes WHERE id=?", &s) == 0) {
            sq_bind_int(s, 1, cid);
            if (sq_step(s) == SQ_ROW) exists = sq_col_int(s, 0) > 0;
            sq_finalize(s);
        }
        if (!exists) {
            redirect_msg(res, "/admin/classes", "err", "班级不存在");
            return;
        }
    }

    if (!http_form_field(req, "student_no", student_no, sizeof(student_no))) student_no[0] = '\0';
    if (!http_form_field(req, "name", name, sizeof(name))) name[0] = '\0';
    if (!http_form_field(req, "username", username, sizeof(username))) username[0] = '\0';
    if (!http_form_field(req, "password", password, sizeof(password))) password[0] = '\0';
    str_trim(student_no);
    str_trim(name);
    str_trim(username);

    if (!student_no[0] || !name[0]) {
        redirect_msg(res, path, "err", "学号和姓名不能为空");
        return;
    }
    if (!username[0]) snprintf(username, sizeof(username), "%s", student_no);
    if (strlen(password) < 6) {
        redirect_msg(res, path, "err", "初始密码至少 6 位");
        return;
    }

    if (create_student_account(db, &app->cfg, username, password,
                               student_no, name, cid, errbuf, sizeof(errbuf)) < 0) {
        redirect_msg(res, path, "err", errbuf);
        return;
    }

    db_audit(db, u->user_id, u->username, "添加学生", student_no, name, req->ip);
    redirect_msg(res, path, "ok", "学生已加入本班并完成选课");
}

/* ------------------------------------------------------------------ */
/* 课程管理                                                            */
/* ------------------------------------------------------------------ */
void handle_admin_courses(const app_ctx *app, const session_user *u,
                          http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    strbuf sb;
    sqlite3_stmt *q = NULL, *tq = NULL, *cq = NULL;

    sb_init(&sb);
    view_doc_begin(&sb, "课程管理", u, "/admin/courses");
    view_flash_from_query(&sb, req);

    sb_add(&sb, "<div class=\"card\"><h2>新增开课</h2>"
                "<form method=\"post\" action=\"/admin/courses/create\">");
    view_hidden_csrf(&sb, u->csrf);
    sb_add(&sb, "<div class=\"row\">"
        "<div style=\"width:140px\"><label>课程代码</label>"
        "<input type=\"text\" name=\"code\" maxlength=\"32\" placeholder=\"CS1-301\" required></div>"
        "<div style=\"width:180px\"><label>课程名称</label>"
        "<input type=\"text\" name=\"name\" maxlength=\"96\" placeholder=\"操作系统\" required></div>"
        "<div style=\"width:100px\"><label>学分</label>"
        "<input type=\"number\" name=\"credit\" step=\"0.5\" min=\"0.5\" max=\"20\" value=\"3\" required></div>"
        "<div style=\"width:100px\"><label>学时</label>"
        "<input type=\"number\" name=\"hours\" min=\"0\" max=\"400\" value=\"48\" required></div>"
        "<div style=\"width:150px\"><label>学期</label>"
        "<input type=\"text\" name=\"semester\" maxlength=\"32\" value=\"2024-2025-2\" required></div>"
        "<div style=\"width:170px\"><label>授课教师</label><select name=\"teacher_id\">");

    if (sq_prepare(db, "SELECT id,name FROM teachers ORDER BY name", &tq) == 0) {
        while (sq_step(tq) == SQ_ROW) {
            sb_add(&sb, "<option value=\"");
            sb_addint(&sb, sq_col_int64(tq, 0));
            sb_add(&sb, "\">");
            sb_addesc(&sb, sq_col_text(tq, 1));
            sb_add(&sb, "</option>");
        }
        sq_finalize(tq);
    }
    sb_add(&sb, "</select></div><div style=\"width:170px\"><label>教学班</label><select name=\"class_id\">");
    if (sq_prepare(db, "SELECT id,name FROM classes ORDER BY name", &cq) == 0) {
        while (sq_step(cq) == SQ_ROW) {
            sb_add(&sb, "<option value=\"");
            sb_addint(&sb, sq_col_int64(cq, 0));
            sb_add(&sb, "\">");
            sb_addesc(&sb, sq_col_text(cq, 1));
            sb_add(&sb, "</option>");
        }
        sq_finalize(cq);
    }
    sb_add(&sb, "</select></div>"
        "<div><button class=\"btn\" type=\"submit\">新增课程</button></div></div>"
        "<div class=\"muted\" style=\"margin-top:10px\">新增开课时会自动把该教学班的全部学生加入选课名单。</div>"
        "</form></div>");

    sb_add(&sb, "<div class=\"card\"><h2>开课列表</h2>");
    if (sq_prepare(db,
        "SELECT c.id,c.code,c.name,c.credit,c.hours,c.semester,"
        " IFNULL(t.name,'—'), IFNULL(cl.name,'—'),"
        " (SELECT COUNT(*) FROM enrollments e WHERE e.course_id=c.id) "
        "FROM courses c "
        "LEFT JOIN teachers t ON t.id=c.teacher_id "
        "LEFT JOIN classes cl ON cl.id=c.class_id "
        "ORDER BY c.semester DESC, c.name", &q) != 0) {
        view_alert(&sb, 2, "读取失败。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    sb_add(&sb, "<table><thead><tr><th>代码</th><th>课程名称</th>"
                "<th class=\"num\">学分</th><th class=\"num\">学时</th><th>学期</th>"
                "<th>教师</th><th>教学班</th><th class=\"num\">选课人数</th><th>操作</th>"
                "</tr></thead><tbody>");
    {
        int rows = 0;
        while (sq_step(q) == SQ_ROW) {
            char url[64];
            rows++;
            sb_add(&sb, "<tr><td class=\"mono\">");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addf1(&sb, sq_col_double(q, 3));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 4));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 5));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 6));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 7));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 8));
            sb_add(&sb, "</td><td>");

            snprintf(url, sizeof(url), "/admin/courses/delete");
            sb_add(&sb, "<form method=\"post\" action=\"");
            sb_addesc_attr(&sb, url);
            sb_add(&sb, "\" style=\"display:inline\" "
                        "onsubmit=\"return confirm('删除该开课记录会同时删除其成绩，确定继续？')\">");
            view_hidden_csrf(&sb, u->csrf);
            sb_add(&sb, "<input type=\"hidden\" name=\"cid\" value=\"");
            sb_addint(&sb, sq_col_int64(q, 0));
            sb_add(&sb, "\"><button class=\"btn sm danger\" type=\"submit\">删除</button></form>");
            sb_add(&sb, "</td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"9\" class=\"muted\" style=\"padding:20px;text-align:center\">"
                        "暂无课程</td></tr>");
        }
    }
    sq_finalize(q);
    sb_add(&sb, "</tbody></table></div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_admin_course_create(const app_ctx *app, const session_user *u,
                                http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    char code[40], name[104], sem[40], cts[24], cls[24], crs[24], hrs[24];
    long long teacher_id, class_id;
    double credit;
    long hours;
    sqlite3_stmt *st = NULL;
    long long cid;
    char *end;

    if (!http_form_field(req, "code", code, sizeof(code))) code[0] = '\0';
    if (!http_form_field(req, "name", name, sizeof(name))) name[0] = '\0';
    if (!http_form_field(req, "semester", sem, sizeof(sem))) sem[0] = '\0';
    if (!http_form_field(req, "teacher_id", cts, sizeof(cts))) cts[0] = '\0';
    if (!http_form_field(req, "class_id", cls, sizeof(cls))) cls[0] = '\0';
    if (!http_form_field(req, "credit", crs, sizeof(crs))) crs[0] = '\0';
    if (!http_form_field(req, "hours", hrs, sizeof(hrs))) hrs[0] = '\0';
    str_trim(code);
    str_trim(name);
    str_trim(sem);

    teacher_id = parse_id(cts);
    class_id = parse_id(cls);
    credit = strtod(crs, &end);
    hours = strtol(hrs, &end, 10);

    if (!code[0] || !name[0] || !sem[0] || teacher_id < 0 || class_id < 0) {
        redirect_msg(res, "/admin/courses", "err", "请完整填写课程信息");
        return;
    }
    if (credit <= 0.0 || credit > 20.0) {
        redirect_msg(res, "/admin/courses", "err", "学分需在 0.5 - 20 之间");
        return;
    }
    if (hours < 0 || hours > 400) {
        redirect_msg(res, "/admin/courses", "err", "学时不合法");
        return;
    }

    if (sq_prepare(db, "INSERT INTO courses(code,name,credit,hours,semester,teacher_id,class_id)"
                       " VALUES(?,?,?,?,?,?,?)", &st) != 0) {
        redirect_msg(res, "/admin/courses", "err", "创建失败");
        return;
    }
    sq_bind_text(st, 1, code);
    sq_bind_text(st, 2, name);
    sq_bind_double(st, 3, credit);
    sq_bind_int(st, 4, hours);
    sq_bind_text(st, 5, sem);
    sq_bind_int(st, 6, teacher_id);
    sq_bind_int(st, 7, class_id);
    if (sq_step(st) != SQ_DONE) {
        sq_finalize(st);
        redirect_msg(res, "/admin/courses", "err", "同一班级同一学期已有相同课程代码");
        return;
    }
    cid = sq_last_insert_id(db);
    sq_finalize(st);

    /* 自动为该教学班全部学生选课 */
    {
        sqlite3_stmt *s = NULL;
        int added = 0;
        if (sq_prepare(db, "INSERT INTO enrollments(student_id,course_id,semester) "
                           "SELECT id,?,? FROM students WHERE class_id=?", &s) == 0) {
            sq_bind_int(s, 1, cid);
            sq_bind_text(s, 2, sem);
            sq_bind_int(s, 3, class_id);
            if (sq_step(s) == SQ_DONE) added = sq_changes(db);
            sq_finalize(s);
        }
        {
            char detail[160];
            snprintf(detail, sizeof(detail), "%s %s，自动选课 %d 人", code, sem, added);
            db_audit(db, u->user_id, u->username, "新增开课", name, detail, req->ip);
        }
    }

    redirect_msg(res, "/admin/courses", "ok", "课程已创建并完成选课");
}

void handle_admin_course_delete(const app_ctx *app, const session_user *u,
                                http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    char v[24];
    long long cid;
    sqlite3_stmt *st = NULL;

    if (!http_form_field(req, "cid", v, sizeof(v)) || (cid = parse_id(v)) < 0) {
        redirect_msg(res, "/admin/courses", "err", "参数错误");
        return;
    }
    if (sq_prepare(db, "DELETE FROM courses WHERE id=?", &st) != 0) {
        redirect_msg(res, "/admin/courses", "err", "删除失败（可能仍有成绩记录引用）");
        return;
    }
    sq_bind_int(st, 1, cid);
    sq_step(st);
    sq_finalize(st);

    db_audit(db, u->user_id, u->username, "删除开课", v, "", req->ip);
    redirect_msg(res, "/admin/courses", "ok", "课程及其成绩已删除");
}

/* ------------------------------------------------------------------ */
/* 学生名册                                                            */
/* ------------------------------------------------------------------ */
void handle_admin_students(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    strbuf sb;
    sqlite3_stmt *q = NULL;
    char kw[128];
    char like[160];
    int has_kw;
    strbuf sql;

    sb_init(&sb);
    sb_init(&sql);

    has_kw = http_form_field(req, "kw", kw, sizeof(kw)) && kw[0];
    str_trim(kw);

    view_doc_begin(&sb, "学生名册", u, "/admin/students");

    sb_add(&sb, "<div class=\"card\"><h2>名册查询</h2>"
                "<form method=\"get\" action=\"/admin/students\"><div class=\"row\">"
                "<div><label>学号或姓名</label><input type=\"text\" name=\"kw\" value=\"");
    sb_addesc_attr(&sb, has_kw ? kw : "");
    sb_add(&sb, "\" placeholder=\"支持模糊查询\" style=\"width:240px\"></div>"
                "<div><button class=\"btn\" type=\"submit\">查询</button></div>"
                "</div></form></div>");

    sb_add(&sql,
        "SELECT s.student_no, s.name, cl.name, cl.major, cl.grade_year,"
        " (SELECT COUNT(*) FROM enrollments e WHERE e.student_id=s.id), s.phone "
        "FROM students s JOIN classes cl ON cl.id=s.class_id ");
    if (has_kw) sb_add(&sql, "WHERE s.student_no LIKE ? OR s.name LIKE ? ");
    sb_add(&sql, "ORDER BY cl.name, s.student_no");

    sb_add(&sb, "<div class=\"card\"><h2>学生名册</h2>");
    if (sq_prepare(db, sb_str(&sql), &q) != 0) {
        view_alert(&sb, 2, "查询失败。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        sb_free(&sql);
        return;
    }
    if (has_kw) {
        snprintf(like, sizeof(like), "%%%s%%", kw);
        sq_bind_text(q, 1, like);
        sq_bind_text(q, 2, like);
    }

    sb_add(&sb, "<table><thead><tr><th>学号</th><th>姓名</th><th>班级</th>"
                "<th>专业</th><th class=\"num\">年级</th>"
                "<th class=\"num\">选课数</th><th>联系电话</th></tr></thead><tbody>");
    {
        int rows = 0;
        while (sq_step(q) == SQ_ROW) {
            rows++;
            sb_add(&sb, "<tr><td class=\"mono\">");
            sb_addesc(&sb, sq_col_text(q, 0));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 3));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 4));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, sq_col_int(q, 5));
            sb_add(&sb, "</td><td class=\"muted\">");
            sb_addesc(&sb, sq_col_text(q, 6));
            sb_add(&sb, "</td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"7\" class=\"muted\" style=\"padding:20px;text-align:center\">"
                        "没有符合条件的学生</td></tr>");
        }
    }
    sq_finalize(q);
    sb_add(&sb, "</tbody></table></div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
    sb_free(&sql);
}

/* ------------------------------------------------------------------ */
/* 操作日志                                                            */
/* ------------------------------------------------------------------ */
void handle_admin_logs(const app_ctx *app, const session_user *u,
                       http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    strbuf sb;
    sqlite3_stmt *q = NULL;

    (void)req;
    sb_init(&sb);
    view_doc_begin(&sb, "操作日志", u, "/admin/logs");

    sb_add(&sb, "<div class=\"card\"><h2>最近 200 条系统操作<small>用于成绩异动的审计追踪</small></h2>");
    if (sq_prepare(db, "SELECT created_at,username,action,target,detail,ip "
                       "FROM audit_logs ORDER BY id DESC LIMIT 200", &q) != 0) {
        view_alert(&sb, 2, "读取日志失败。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    sb_add(&sb, "<table><thead><tr><th>时间</th><th>操作人</th><th>动作</th>"
                "<th>对象</th><th>详情</th><th>来源 IP</th></tr></thead><tbody>");
    {
        int rows = 0;
        while (sq_step(q) == SQ_ROW) {
            rows++;
            sb_add(&sb, "<tr><td class=\"mono muted\" style=\"white-space:nowrap\">");
            sb_addesc(&sb, sq_col_text(q, 0));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</td><td><span class=\"badge b-info\">");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</span></td><td>");
            sb_addesc(&sb, sq_col_text(q, 3));
            sb_add(&sb, "</td><td class=\"muted\">");
            sb_addesc(&sb, sq_col_text(q, 4));
            sb_add(&sb, "</td><td class=\"mono muted\">");
            sb_addesc(&sb, sq_col_text(q, 5));
            sb_add(&sb, "</td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"6\" class=\"muted\" style=\"padding:20px;text-align:center\">"
                        "暂无日志</td></tr>");
        }
    }
    sq_finalize(q);

    sb_add(&sb, "</tbody></table></div>");
    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

/* ------------------------------------------------------------------ */
/* 系统设置                                                            */
/* ------------------------------------------------------------------ */
void handle_admin_config(const app_ctx *app, const session_user *u,
                         http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    strbuf sb;
    char buf[512];
    double wr = db_cfg_double(db, "weight_regular", 0.3);
    double wf = db_cfg_double(db, "weight_final", 0.7);
    double scale = db_cfg_double(db, "gpa_scale", 5.0);
    int open = db_cfg_int(db, "grade_open", 1);

    sb_init(&sb);
    view_doc_begin(&sb, "系统设置", u, "/admin/config");
    view_flash_from_query(&sb, req);

    sb_add(&sb, "<div class=\"card\"><h2>成绩计算口径</h2><table><tbody>"
        "<tr><td style=\"width:200px\" class=\"muted\">平时成绩权重</td><td>");
    sb_addf1(&sb, wr * 100.0);
    sb_add(&sb, "%</td></tr><tr><td class=\"muted\">期末成绩权重</td><td>");
    sb_addf1(&sb, wf * 100.0);
    sb_add(&sb, "%</td></tr><tr><td class=\"muted\">绩点制</td><td>");
    sb_addf1(&sb, scale);
    sb_add(&sb, " 分制（单科绩点 = 总评 ÷ 10 − 5）</td></tr>"
        "<tr><td class=\"muted\">修改方式</td><td class=\"muted\">"
        "权重保存在 system_config 表，属于固化配置。需要调整时请联系维护人员，"
        "无需重新编译程序。</td></tr></tbody></table></div>");

    sb_add(&sb, "<div class=\"card\"><h2>成绩录入开关</h2><p class=\"muted\" style=\"margin-top:0\">");
    if (open) {
        sb_add(&sb, "当前状态：<span class=\"badge b-ok\">开放</span>　教师可以录入和修改成绩。");
    } else {
        sb_add(&sb, "当前状态：<span class=\"badge b-bad\">已关闭</span>　教师端变为只读。");
    }
    sb_add(&sb, "</p><form method=\"post\" action=\"/admin/config/toggle\">");
    view_hidden_csrf(&sb, u->csrf);
    sb_add(&sb, "<input type=\"hidden\" name=\"open\" value=\"");
    sb_add(&sb, open ? "0" : "1");
    sb_add(&sb, "\"><button class=\"btn ");
    sb_add(&sb, open ? "danger" : "");
    sb_add(&sb, "\" type=\"submit\">");
    sb_add(&sb, open ? "关闭成绩录入" : "开放成绩录入");
    sb_add(&sb, "</button></form></div>");

    sb_add(&sb, "<div class=\"card\"><h2>数据库备份</h2>"
                "<p class=\"muted\" style=\"margin-top:0\">"
                "全部数据（学生、课程、成绩、账号）都保存在程序目录下的一个数据库文件中。"
                "备份就是复制这个文件。</p>");
    snprintf(buf, sizeof(buf), "<div class=\"mono\" style=\"background:var(--paper-2);"
             "border:1px dashed var(--line-strong);border-radius:var(--r-sm);padding:10px 12px;"
             "margin-bottom:14px;color:var(--ink-2);word-break:break-all\">%s%s</div>",
             app_dir(), app->cfg.db_rel);
    sb_add(&sb, buf);
    sb_add(&sb, "<form method=\"post\" action=\"/admin/config/backup\" "
                "onsubmit=\"return confirm('立即生成一份数据库副本？')\">");
    view_hidden_csrf(&sb, u->csrf);
    sb_add(&sb, "<button class=\"btn\" type=\"submit\">立即备份到 backup 目录</button></form>");
    sb_add(&sb, "</div>");

    sb_add(&sb, "<div class=\"card\"><h2>运行信息</h2><table><tbody>"
                "<tr><td style=\"width:200px\" class=\"muted\">数据库引擎</td><td>SQLite ");
    sb_addesc(&sb, sq_version());
    sb_add(&sb, "（Windows 系统自带）</td></tr><tr><td class=\"muted\">监听端口</td><td>");
    sb_addint(&sb, app->cfg.port);
    sb_add(&sb, "</td></tr><tr><td class=\"muted\">会话有效期</td><td>");
    sb_addint(&sb, app->cfg.session_hours);
    sb_add(&sb, " 小时</td></tr><tr><td class=\"muted\">密码散列</td><td>PBKDF2-HMAC-SHA256 / ");
    sb_addint(&sb, app->cfg.pbkdf2_iters);
    sb_add(&sb, " 次迭代</td></tr></tbody></table></div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_admin_config_toggle(const app_ctx *app, const session_user *u,
                                http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    char v[8];
    sqlite3_stmt *st = NULL;
    int open = 1;

    if (http_form_field(req, "open", v, sizeof(v))) open = atoi(v) ? 1 : 0;

    if (sq_prepare(db, "UPDATE system_config SET value=? WHERE key='grade_open'", &st) == 0) {
        sq_bind_text(st, 1, open ? "1" : "0");
        sq_step(st);
        sq_finalize(st);
    }
    db_audit(db, u->user_id, u->username, open ? "开放成绩录入" : "关闭成绩录入", "", "", req->ip);
    redirect_msg(res, "/admin/config", "ok", open ? "成绩录入已开放" : "成绩录入已关闭");
}

void handle_admin_config_backup(const app_ctx *app, const session_user *u,
                                http_request *req, http_response *res)
{
    char src_utf8[512];
    wchar_t src[MAX_PATH], dst[MAX_PATH];
    char stamp[32];
    char dst_rel[128];
    SYSTEMTIME st;

    (void)req;
    GetLocalTime(&st);
    snprintf(stamp, sizeof(stamp), "%04d%02d%02d_%02d%02d%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    app_mkdir("backup");
    snprintf(dst_rel, sizeof(dst_rel), "backup\\grade_%s.db", stamp);

    if (app_path(app->cfg.db_rel, src_utf8, sizeof(src_utf8)) == 0 &&
        app_wpath(src_utf8, src, MAX_PATH) == 0 &&
        app_wpath(dst_rel, dst, MAX_PATH) == 0) {

        /* 单线程运行，此刻没有进行中的写事务，直接复制是安全的 */
        if (CopyFileW(src, dst, FALSE)) {
            db_audit(app->db, u->user_id, u->username, "备份数据库", dst_rel, "", "");
            redirect_msg(res, "/admin/config", "ok", "备份完成，已保存到 backup 目录");
            return;
        }
    }
    redirect_msg(res, "/admin/config", "err", "备份失败，请检查目录写入权限");
}
