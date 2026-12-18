/* views_teacher.c - 教师端：任课课程 / 成绩录入 / 班级统计
 *
 * 越权防护：每个涉及具体课程的入口都会校验 courses.teacher_id 是否等于
 * 当前登录教师，避免改 URL 里的课程 id 就能改别人课程的成绩。
 */
#include "views.h"
#include "appctx.h"
#include "db.h"
#include "gpa.h"
#include "grade_store.h"
#include "strbuf.h"
#include "timestamp.h"
#include "xstr.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

long long view_my_teacher_id(sqlite3 *db, long long uid)
{
    sqlite3_stmt *st = NULL;
    long long tid = -1;

    if (sq_prepare(db, "SELECT id FROM teachers WHERE user_id=?", &st) != 0) return -1;
    sq_bind_int(st, 1, uid);
    if (sq_step(st) == SQ_ROW) tid = sq_col_int64(st, 0);
    sq_finalize(st);
    return tid;
}

/* 课程信息 + 归属校验。返回 1 允许访问。
 * 导出为 view_ 前缀：Excel 导入页（views_import.c）必须用同一套归属判断，
 * 否则两处各写一份，早晚有一处忘记校验 teacher_id。 */
int view_load_course(sqlite3 *db, long long tid, long long cid,
                     char *name, size_t namecap, char *klass, size_t klasscap,
                     char *semester, size_t semcap, double *credit)
{
    sqlite3_stmt *st = NULL;
    int ok = 0;

    if (sq_prepare(db,
        "SELECT c.name, IFNULL(cl.name,''), c.semester, c.credit "
        "FROM courses c LEFT JOIN classes cl ON cl.id=c.class_id "
        "WHERE c.id=? AND c.teacher_id=?", &st) != 0)
        return 0;

    sq_bind_int(st, 1, cid);
    sq_bind_int(st, 2, tid);
    if (sq_step(st) == SQ_ROW) {
        snprintf(name, namecap, "%s", sq_col_text(st, 0));
        snprintf(klass, klasscap, "%s", sq_col_text(st, 1));
        snprintf(semester, semcap, "%s", sq_col_text(st, 2));
        if (credit) *credit = sq_col_double(st, 3);
        ok = 1;
    }
    sq_finalize(st);
    return ok;
}

void handle_teacher_courses(const app_ctx *app, const session_user *u,
                            http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    sqlite3_stmt *q = NULL;
    strbuf sb;

    (void)req;
    sb_init(&sb);
    view_doc_begin(&sb, "任课课程", u, "/teacher");

    if (tid < 0) {
        view_alert(&sb, 2, "未找到你的教师档案，请联系管理员。");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    sb_add(&sb, "<div class=\"card\"><h2>我任教的课程</h2>");

    if (sq_prepare(db,
        "SELECT c.id, c.code, c.name, IFNULL(cl.name,'—'), c.semester, c.credit,"
        " (SELECT COUNT(*) FROM enrollments e WHERE e.course_id=c.id),"
        " (SELECT COUNT(*) FROM enrollments e JOIN grades g ON g.enrollment_id=e.id"
        "   WHERE e.course_id=c.id) "
        "FROM courses c LEFT JOIN classes cl ON cl.id=c.class_id "
        "WHERE c.teacher_id=? ORDER BY c.semester DESC, c.name", &q) != 0) {
        view_alert(&sb, 2, "查询失败。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }
    sq_bind_int(q, 1, tid);

    sb_add(&sb, "<table><thead><tr><th>课程代码</th><th>课程名称</th><th>教学班</th>"
                "<th>学期</th><th class=\"num\">学分</th><th class=\"num\">学生数</th>"
                "<th class=\"num\">已录成绩</th><th>操作</th></tr></thead><tbody>");

    {
        int rows = 0;
        while (sq_step(q) == SQ_ROW) {
            long long cid = sq_col_int64(q, 0);
            int students = sq_col_int(q, 6);
            int graded = sq_col_int(q, 7);
            char href[64];
            char buf[32];

            rows++;
            sb_add(&sb, "<tr><td class=\"mono\">");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 3));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 4));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addf1(&sb, sq_col_double(q, 5));
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addint(&sb, students);
            sb_add(&sb, "</td><td class=\"num\">");

            snprintf(buf, sizeof(buf), "%d / %d", graded, students);
            if (graded >= students && students > 0) {
                sb_add(&sb, "<span class=\"badge b-ok\">已录完</span>");
            } else if (graded == 0) {
                sb_add(&sb, "<span class=\"badge b-bad\">未录入</span>");
            } else {
                sb_addesc(&sb, buf);
            }
            sb_add(&sb, "</td><td>");

            snprintf(href, sizeof(href), "/teacher/course/%lld", cid);
            sb_add(&sb, "<a class=\"btn sm ghost\" href=\"");
            sb_addesc_attr(&sb, href);
            sb_add(&sb, "\">录入成绩</a> ");

            snprintf(href, sizeof(href), "/teacher/stats/%lld", cid);
            sb_add(&sb, "<a class=\"btn sm ghost\" href=\"");
            sb_addesc_attr(&sb, href);
            sb_add(&sb, "\">成绩统计</a>");

            snprintf(href, sizeof(href), "/teacher/import/%lld", cid);
            sb_add(&sb, "<a class=\"btn sm ghost\" href=\"");
            sb_addesc_attr(&sb, href);
            sb_add(&sb, "\">Excel 导入</a>");

            sb_add(&sb, "</td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"8\" class=\"muted\" style=\"padding:24px;text-align:center\">"
                        "暂无任教课程。课程由教务管理员分配。</td></tr>");
        }
    }
    sq_finalize(q);

    sb_add(&sb, "</tbody></table></div>");
    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

static void render_grade_form(const app_ctx *app, const session_user *u,
                              long long cid, http_response *res,
                              const char *msg, int msg_kind)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    char cname[128], kname[64], semester[64];
    double credit = 0.0;
    sqlite3_stmt *q = NULL;
    strbuf sb;
    double wr = db_cfg_double(db, "weight_regular", 0.3);
    double wf = db_cfg_double(db, "weight_final", 0.7);
    int open = db_cfg_int(db, "grade_open", 1);

    sb_init(&sb);
    view_doc_begin_nav(&sb, "成绩录入", u, "/teacher", "/teacher", "任课课程");

    if (tid < 0 || !view_load_course(db, tid, cid, cname, sizeof(cname), kname, sizeof(kname),
                                semester, sizeof(semester), &credit)) {
        view_alert(&sb, 2, "课程不存在，或你没有该课程的操作权限。");
        view_doc_end(&sb);
        http_res_html(res, 403, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    if (msg && msg[0]) view_alert(&sb, msg_kind, msg);
    if (!open) {
        view_alert(&sb, 2, "教务处已关闭成绩录入。当前为只读状态，需要修改请联系管理员。");
    }

    sb_add(&sb, "<div class=\"card\"><h2>");
    sb_addesc(&sb, cname);
    sb_add(&sb, "<small>");
    sb_addesc(&sb, kname);
    sb_add(&sb, " · ");
    sb_addesc(&sb, semester);
    sb_add(&sb, " · ");
    sb_addf1(&sb, credit);
    sb_add(&sb, " 学分</small></h2>");

    {
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "总评 = 平时 × %.0f%% + 期末 × %.0f%%。留空表示尚未录入；"
                 "补考成绩仅在正考不及格时填写，原始成绩会保留。",
                 wr * 100.0, wf * 100.0);
        sb_add(&sb, "<div class=\"muted\" style=\"margin-bottom:14px;line-height:1.9\">");
        sb_addesc(&sb, buf);
        sb_add(&sb, "</div>");
    }

    /* 批量录入入口：教师手上通常已经有整班成绩表，逐格敲 30 行容易抄错 */
    {
        char href[64];
        snprintf(href, sizeof(href), "/teacher/import/%lld", cid);
        sb_add(&sb, "<div class=\"row\" style=\"margin:0 0 14px;padding:12px 14px;"
                    "background:var(--paper-2);border:1px dashed var(--line-strong);"
                    "border-radius:var(--r-sm);align-items:center\">"
                    "<div style=\"flex:1;min-width:240px;font-size:13px;color:var(--ink-2);"
                    "line-height:1.7\">手上有现成的成绩表？上传 Excel 即可批量录入，"
                    "系统先逐行预览、确认后才写库。</div><div>"
                    "<a class=\"btn sm\" href=\"");
        sb_addesc_attr(&sb, href);
        sb_add(&sb, "\">从 Excel 导入</a></div></div>");
    }

    sb_add(&sb, "<form method=\"post\" action=\"");
    {
        char act[64];
        snprintf(act, sizeof(act), "/teacher/course/%lld", cid);
        sb_addesc_attr(&sb, act);
    }
    sb_add(&sb, "\">");
    view_hidden_csrf(&sb, u->csrf);

    sb_add(&sb, "<table class=\"entry\"><thead><tr><th>学号</th><th>姓名</th>"
                "<th class=\"num\">平时</th><th class=\"num\">期中</th><th class=\"num\">期末</th>"
                "<th class=\"num\">总评</th><th class=\"num\">补考/重修</th>"
                "</tr></thead><tbody>");

    if (sq_prepare(db,
        "SELECT e.id, s.student_no, s.name,"
        " g.regular_score, g.midterm_score, g.final_score, g.total_score,"
        " (SELECT g3.total_score FROM grades g3 WHERE g3.enrollment_id=e.id"
        "   AND g3.attempt IN ('补考','重修') ORDER BY g3.total_score DESC LIMIT 1),"
        " (SELECT g4.attempt FROM grades g4 WHERE g4.enrollment_id=e.id"
        "   AND g4.attempt IN ('补考','重修') ORDER BY g4.total_score DESC LIMIT 1)"
        "FROM enrollments e JOIN students s ON s.id=e.student_id "
        "LEFT JOIN grades g ON g.id=(SELECT g2.id FROM grades g2 WHERE g2.enrollment_id=e.id"
        "  AND g2.attempt='正常' ORDER BY g2.id DESC LIMIT 1) "
        "WHERE e.course_id=? ORDER BY s.student_no", &q) != 0) {
        view_alert(&sb, 2, "读取学生名单失败。");
        sb_add(&sb, "</tbody></table></div>");
        view_doc_end(&sb);
        http_res_html(res, 500, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }
    sq_bind_int(q, 1, cid);

    {
        int rows = 0;
        char v[32];
        char fname[48];
        while (sq_step(q) == SQ_ROW) {
            long long eid = sq_col_int64(q, 0);
            int total_null = sq_col_isnull(q, 6);
            double total = sq_col_double(q, 6);
            char ro[16];

            rows++;
            sb_add(&sb, "<tr><td class=\"mono\">");
            sb_addesc(&sb, sq_col_text(q, 1));
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, sq_col_text(q, 2));
            sb_add(&sb, "</td>");

            /* 三个成绩输入框 */
            {
                int cols[3] = { 3, 4, 5 };
                const char *names[3] = { "r", "m", "f" };
                int i;
                for (i = 0; i < 3; i++) {
                    sb_add(&sb, "<td class=\"num\">");
                    snprintf(fname, sizeof(fname), "%s_%lld", names[i], eid);
                    fmt_score_input(sq_col_isnull(q, cols[i]) ? NAN : sq_col_double(q, cols[i]), v, sizeof(v));
                    sb_add(&sb, "<input type=\"number\" step=\"0.1\" min=\"0\" max=\"100\" name=\"");
                    sb_addesc_attr(&sb, fname);
                    sb_add(&sb, "\" value=\"");
                    sb_addesc_attr(&sb, v);
                    sb_add(&sb, "\"");
                    if (!open) sb_add(&sb, " readonly");
                    sb_add(&sb, "></td>");
                }
            }

            sb_add(&sb, "<td class=\"num\" style=\"font-weight:600\">");
            if (total_null) sb_add(&sb, "<span class=\"muted\">—</span>");
            else sb_addf1(&sb, total);

            /* 不及格时才允许填补考，已及格则显示"已通过" */
            sb_add(&sb, "</td><td class=\"num\">");
            snprintf(fname, sizeof(fname), "k_%lld", eid);
            if (!total_null && total >= 60.0 && sq_col_isnull(q, 7)) {
                sb_add(&sb, "<span class=\"badge b-ok\">已通过</span>");
            } else {
                snprintf(ro, sizeof(ro), "%s", open ? "" : " readonly");
                fmt_score_input(sq_col_isnull(q, 7) ? NAN : sq_col_double(q, 7), v, sizeof(v));
                sb_add(&sb, "<input type=\"number\" step=\"0.1\" min=\"0\" max=\"100\" name=\"");
                sb_addesc_attr(&sb, fname);
                sb_add(&sb, "\" value=\"");
                sb_addesc_attr(&sb, v);
                sb_add(&sb, "\" placeholder=\"60-100\"");
                sb_add(&sb, ro);
                sb_add(&sb, ">");
            }
            sb_add(&sb, "</td></tr>");
        }
        if (rows == 0) {
            sb_add(&sb, "<tr><td colspan=\"7\" class=\"muted\" style=\"padding:24px;text-align:center\">"
                        "该课程暂无选课学生</td></tr>");
        }
    }
    sq_finalize(q);

    sb_add(&sb, "</tbody></table>");

    if (open) {
        sb_add(&sb, "<div class=\"row\" style=\"margin-top:16px\">"
                    "<div><label>补考成绩的记录类型</label>"
                    "<select name=\"makeup_kind\" style=\"width:140px\">"
                    "<option value=\"补考\">补考</option>"
                    "<option value=\"重修\">重修</option></select></div>"
                    "<div><button class=\"btn\" type=\"submit\">保存本次录入</button></div>"
                    "<div class=\"muted\" style=\"padding-bottom:8px\">"
                    "保存后总评自动计算，操作会记入日志</div></div>");
    }
    sb_add(&sb, "</form></div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_teacher_grade_form(const app_ctx *app, const session_user *u,
                               http_request *req, http_response *res)
{
    long long cid = parse_id(http_path_param(req, "cid"));
    char msg[256];

    if (cid < 0) {
        http_res_text(res, 400, "400 参数错误");
        return;
    }
    if (http_form_field(req, "ok", msg, sizeof(msg)) && msg[0]) {
        render_grade_form(app, u, cid, res, msg, 1);
        return;
    }
    if (http_form_field(req, "err", msg, sizeof(msg)) && msg[0]) {
        render_grade_form(app, u, cid, res, msg, 2);
        return;
    }
    render_grade_form(app, u, cid, res, "", 0);
}

void handle_teacher_grade_save(const app_ctx *app, const session_user *u,
                               http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    long long cid = parse_id(http_path_param(req, "cid"));
    char cname[128], kname[64], semester[64];
    char kind[16];
    sqlite3_stmt *q = NULL;
    long long eids[512];
    int n = 0, i;
    int errors = 0;
    char first_err[160] = "";
    double wr = db_cfg_double(db, "weight_regular", 0.3);
    double wf = db_cfg_double(db, "weight_final", 0.7);
    char ts[32];

    if (cid < 0) { http_res_text(res, 400, "400 参数错误"); return; }

    if (!view_load_course(db, tid, cid, cname, sizeof(cname), kname, sizeof(kname),
                     semester, sizeof(semester), NULL)) {
        http_res_text(res, 403, "403 无权操作该课程");
        return;
    }

    if (db_cfg_int(db, "grade_open", 1) != 1) {
        char loc[256], enc[160];
        url_encode("教务处已关闭成绩录入，当前不能提交", enc, sizeof(enc));
        snprintf(loc, sizeof(loc), "/teacher/course/%lld?err=%s", cid, enc);
        http_res_redirect(res, loc);
        return;
    }

    if (!http_form_field(req, "makeup_kind", kind, sizeof(kind))) {
        snprintf(kind, sizeof(kind), "补考");
    }
    if (strcmp(kind, "重修") != 0) snprintf(kind, sizeof(kind), "补考");

    now_local_str(ts, sizeof(ts));

    /* 先取该课程全部选课记录，再逐条读取表单，避免信任表单里的 id */
    if (sq_prepare(db, "SELECT id FROM enrollments WHERE course_id=? ORDER BY id", &q) != 0) {
        http_res_text(res, 500, "500");
        return;
    }
    sq_bind_int(q, 1, cid);
    while (sq_step(q) == SQ_ROW && n < (int)(sizeof(eids) / sizeof(eids[0]))) {
        eids[n++] = sq_col_int64(q, 0);
    }
    sq_finalize(q);

    sq_exec(db, "BEGIN");
    for (i = 0; i < n; i++) {
        char key[48], val[64];
        double reg = NAN, mid = NAN, fin = NAN, mk = NAN;
        int has_reg, has_mid, has_fin, has_mk;

        /* 整行字段都没出现在请求里就跳过——否则一个不完整的提交
         * 会把该学生已有成绩覆盖成 NULL */
        {
            char probe[64];
            int present = 0;
            snprintf(key, sizeof(key), "r_%lld", eids[i]);
            present |= http_form_field(req, key, probe, sizeof(probe));
            snprintf(key, sizeof(key), "m_%lld", eids[i]);
            present |= http_form_field(req, key, probe, sizeof(probe));
            snprintf(key, sizeof(key), "f_%lld", eids[i]);
            present |= http_form_field(req, key, probe, sizeof(probe));
            snprintf(key, sizeof(key), "k_%lld", eids[i]);
            present |= http_form_field(req, key, probe, sizeof(probe));
            if (!present) continue;
        }

        snprintf(key, sizeof(key), "r_%lld", eids[i]);
        has_reg = http_form_field(req, key, val, sizeof(val)) && parse_score(val, &reg) == 1;

        snprintf(key, sizeof(key), "m_%lld", eids[i]);
        has_mid = http_form_field(req, key, val, sizeof(val)) && parse_score(val, &mid) == 1;

        snprintf(key, sizeof(key), "f_%lld", eids[i]);
        has_fin = http_form_field(req, key, val, sizeof(val)) && parse_score(val, &fin) == 1;

        snprintf(key, sizeof(key), "k_%lld", eids[i]);
        has_mk = http_form_field(req, key, val, sizeof(val)) && parse_score(val, &mk) == 1;

        /* 检查是否有越界输入：字段存在但解析失败 */
        {
            char tmp[64];
            snprintf(key, sizeof(key), "r_%lld", eids[i]);
            if (http_form_field(req, key, tmp, sizeof(tmp)) && tmp[0] && parse_score(tmp, NULL) != 1) {
                errors++;
                if (!first_err[0]) snprintf(first_err, sizeof(first_err), "存在非法成绩（需为 0-100 的数字）");
            }
            snprintf(key, sizeof(key), "f_%lld", eids[i]);
            if (http_form_field(req, key, tmp, sizeof(tmp)) && tmp[0] && parse_score(tmp, NULL) != 1) {
                errors++;
                if (!first_err[0]) snprintf(first_err, sizeof(first_err), "存在非法成绩（需为 0-100 的数字）");
            }
            snprintf(key, sizeof(key), "k_%lld", eids[i]);
            if (http_form_field(req, key, tmp, sizeof(tmp)) && tmp[0] && parse_score(tmp, NULL) != 1) {
                errors++;
                if (!first_err[0]) snprintf(first_err, sizeof(first_err), "补考成绩需为 0-100 的数字");
            }
        }

        if (errors > 5) break;

        /* 落库规则集中在 domain/grade_store，与 Excel 导入共用同一份实现 */
        {
            grade_input in;
            memset(&in, 0, sizeof(in));
            in.v[GI_REG] = reg; in.has[GI_REG] = has_reg;
            in.v[GI_MID] = mid; in.has[GI_MID] = has_mid;
            in.v[GI_FIN] = fin; in.has[GI_FIN] = has_fin;
            in.v[GI_MK]  = mk;  in.has[GI_MK]  = has_mk;

            if (grade_store_one(db, eids[i], &in, kind, u->user_id, ts, wr, wf) < 0) {
                errors++;
                if (!first_err[0]) snprintf(first_err, sizeof(first_err), "写入成绩失败");
                break;
            }
        }
    }

    if (errors > 0) {
        char loc[400], enc[200];
        url_encode(first_err[0] ? first_err : "输入有误", enc, sizeof(enc));
        sq_exec(db, "ROLLBACK");
        snprintf(loc, sizeof(loc), "/teacher/course/%lld?err=%s", cid, enc);
        http_res_redirect(res, loc);
        return;
    }

    sq_exec(db, "COMMIT");

    {
        char detail[256];
        char loc[400];
        snprintf(detail, sizeof(detail), "课程 %s（%s）共 %d 名学生", cname, semester, n);
        db_audit(db, u->user_id, u->username, "录入成绩", cname, detail, req->ip);
        {
            char enc[128];
            url_encode("成绩已保存", enc, sizeof(enc));
            snprintf(loc, sizeof(loc), "/teacher/course/%lld?ok=%s", cid, enc);
        }
        http_res_redirect(res, loc);
    }
}

/* ---------- 教师端：课程成绩统计 ---------- */

/* 把"每个学生一行"整份取出来再排序：分数段、分数段名单、总排名
 * 三处共用同一份数据，避免三段 SQL 各算一遍导致口径不一致。 */
typedef struct {
    char no[32];
    char name[96];
    double regular, mid, fin, total;
    int has_total, has_reg, has_mid, has_fin;
    char attempt[16];
    int rank;
} t_row;

static const char *BAND_LABELS[5] = {
    "不及格 (0-59)", "及格 (60-69)", "中等 (70-79)", "良好 (80-89)", "优秀 (90-100)"
};

static int band_of(double total)
{
    if (total < 60.0) return 0;
    if (total < 70.0) return 1;
    if (total < 80.0) return 2;
    if (total < 90.0) return 3;
    return 4;
}

/* 已录入的排前面并按总评降序，同分按学号升序；未录入一律垫底 */
static int t_row_cmp(const void *pa, const void *pb)
{
    const t_row *a = (const t_row *)pa;
    const t_row *b = (const t_row *)pb;

    if (a->has_total != b->has_total) return b->has_total - a->has_total;
    if (a->has_total) {
        if (a->total > b->total + 1e-9) return -1;
        if (a->total < b->total - 1e-9) return 1;
    }
    return strcmp(a->no, b->no);
}

static void t_score_val(strbuf *sb, int has, double v)
{
    sb_add(sb, "<td class=\"num\">");
    if (!has) sb_add(sb, "<span class=\"muted\">—</span>");
    else sb_addf1(sb, v);
    sb_add(sb, "</td>");
}

void handle_teacher_stats(const app_ctx *app, const session_user *u,
                          http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    long long cid = parse_id(http_path_param(req, "cid"));
    char cname[128], kname[64], semester[64];
    double credit = 0.0;
    sqlite3_stmt *q = NULL;
    strbuf sb;
    t_row *rows = NULL;
    int nrows = 0, cap = 0, i;
    int buckets[5] = { 0, 0, 0, 0, 0 };
    int total_n = 0, pass_n = 0, excellent_n = 0, graded = 0;
    double sum = 0.0, mx = -1.0, mn = 999.0;
    char back[64];
    char bandbuf[8];
    int band = -1;

    sb_init(&sb);
    /* cid 非法时页面会走 403 分支，返回目标不能指向一个不存在的课程 */
    if (cid >= 0) {
        snprintf(back, sizeof(back), "/teacher/course/%lld", cid);
        view_doc_begin_nav(&sb, "成绩统计", u, "/teacher", back, "成绩录入");
    } else {
        view_doc_begin_nav(&sb, "成绩统计", u, "/teacher", "/teacher", "任课课程");
    }

    if (cid < 0 || !view_load_course(db, tid, cid, cname, sizeof(cname), kname, sizeof(kname),
                                semester, sizeof(semester), &credit)) {
        view_alert(&sb, 2, "课程不存在，或你没有该课程的查看权限。");
        view_doc_end(&sb);
        http_res_html(res, 403, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    /* 分数段下钻：?band=0..4，非法值（含 abc、9、空）一律忽略，
     * 页面回到"不筛选"状态。用严格字符判断而不是 atoi，
     * 因为 atoi("abc") 会返回 0，等于把非法输入当成"不及格"段。 */
    if (http_form_field(req, "band", bandbuf, sizeof(bandbuf))
        && bandbuf[0] >= '0' && bandbuf[0] <= '4' && bandbuf[1] == '\0') {
        band = bandbuf[0] - '0';
    }

    if (sq_prepare(db,
        "SELECT s.student_no, s.name,"
        " g.regular_score, g.midterm_score, g.final_score, g.total_score, g.attempt "
        "FROM enrollments e JOIN students s ON s.id = e.student_id "
        "LEFT JOIN grades g ON g.id = (SELECT g2.id FROM grades g2 "
        "  WHERE g2.enrollment_id = e.id ORDER BY g2.total_score DESC, g2.id DESC LIMIT 1) "
        "WHERE e.course_id = ? "
        "ORDER BY s.student_no", &q) != 0) {
        view_alert(&sb, 2, "统计失败。");
        view_doc_end(&sb);
        http_res_html(res, 500, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }
    sq_bind_int(q, 1, cid);

    while (sq_step(q) == SQ_ROW) {
        t_row *r;

        if (nrows == cap) {
            int ncap = cap ? cap * 2 : 32;
            t_row *tmp = (t_row *)realloc(rows, (size_t)ncap * sizeof(*rows));
            if (!tmp) break;
            rows = tmp;
            cap = ncap;
        }
        r = &rows[nrows++];
        memset(r, 0, sizeof(*r));
        snprintf(r->no, sizeof(r->no), "%s", sq_col_text(q, 0));
        snprintf(r->name, sizeof(r->name), "%s", sq_col_text(q, 1));
        r->has_reg   = !sq_col_isnull(q, 2);
        r->has_mid   = !sq_col_isnull(q, 3);
        r->has_fin   = !sq_col_isnull(q, 4);
        r->has_total = !sq_col_isnull(q, 5);
        r->regular   = sq_col_double(q, 2);
        r->mid       = sq_col_double(q, 3);
        r->fin       = sq_col_double(q, 4);
        r->total     = sq_col_double(q, 5);
        snprintf(r->attempt, sizeof(r->attempt), "%s", sq_col_text(q, 6));
    }
    sq_finalize(q);

    total_n = nrows;

    /* 排序 + 并列同名次：同分者共用第一个人的名次（1、2、2、4） */
    qsort(rows, (size_t)nrows, sizeof(rows[0]), t_row_cmp);
    for (i = 0; i < nrows; i++) {
        if (!rows[i].has_total) {
            rows[i].rank = 0;                 /* 0 = 未排名（未录入） */
            continue;
        }
        if (i > 0 && rows[i - 1].has_total && rows[i - 1].total - rows[i].total < 1e-9) {
            rows[i].rank = rows[i - 1].rank;
        } else {
            rows[i].rank = i + 1;
        }
    }

    for (i = 0; i < nrows; i++) {
        if (!rows[i].has_total) continue;
        graded++;
        sum += rows[i].total;
        if (rows[i].total > mx) mx = rows[i].total;
        if (rows[i].total < mn) mn = rows[i].total;
        if (rows[i].total >= 60.0) pass_n++;
        if (rows[i].total >= 90.0) excellent_n++;
        buckets[band_of(rows[i].total)]++;
    }

    sb_add(&sb, "<div class=\"card\"><h2>");
    sb_addesc(&sb, cname);
    sb_add(&sb, "<small>");
    sb_addesc(&sb, kname);
    sb_add(&sb, " · ");
    sb_addesc(&sb, semester);
    sb_add(&sb, "</small></h2><div class=\"cards\">");

    {
        char b1[32], b2[32], b3[32], b4[32], b5[32];

        snprintf(b1, sizeof(b1), "%d / %d", graded, total_n);
        view_stat_card(&sb, "已录成绩", b1, "已录 / 应录人数");

        snprintf(b2, sizeof(b2), "%.1f", graded > 0 ? sum / graded : 0.0);
        view_stat_card(&sb, "平均分", graded > 0 ? b2 : "—", "仅统计已录入");

        snprintf(b3, sizeof(b3), "%.1f%%", graded > 0 ? pass_n * 100.0 / graded : 0.0);
        view_stat_card(&sb, "及格率", graded > 0 ? b3 : "—", "总评 ≥ 60");

        snprintf(b4, sizeof(b4), "%.1f%%", graded > 0 ? excellent_n * 100.0 / graded : 0.0);
        view_stat_card(&sb, "优秀率", graded > 0 ? b4 : "—", "总评 ≥ 90");

        if (graded > 0) {
            snprintf(b5, sizeof(b5), "%.1f / %.1f", mx, mn);
            view_stat_card(&sb, "最高 / 最低", b5, "分数区间");
        } else {
            view_stat_card(&sb, "最高 / 最低", "—", "尚无成绩");
        }
    }
    sb_add(&sb, "</div></div>");

    /* 分数段分布：人数可点，点开看该段具体是哪些学生 */
    sb_add(&sb, "<div class=\"card\"><h2>分数段分布<small>按每门课的最高总评统计，点击分数段或人数查看名单</small></h2>");
    {
        sb_add(&sb, "<table><thead><tr><th>分数段</th><th class=\"num\">人数</th>"
                    "<th class=\"num\">占比</th><th style=\"width:45%\">分布</th></tr></thead><tbody>");
        for (i = 0; i < 5; i++) {
            double pct = graded > 0 ? buckets[i] * 100.0 / graded : 0.0;
            char pb[384];
            char lk[96];

            sb_add(&sb, "<tr");
            if (i == band) sb_add(&sb, " style=\"background:var(--secondary-tint)\"");
            sb_add(&sb, "><td>");
            if (buckets[i] > 0) {
                snprintf(lk, sizeof(lk), "/teacher/stats/%lld?band=%d#band", cid, i);
                sb_add(&sb, "<a class=\"link\" href=\"");
                sb_addesc_attr(&sb, lk);
                sb_add(&sb, "\">");
                sb_addesc(&sb, BAND_LABELS[i]);
                sb_add(&sb, "</a>");
            } else {
                sb_add(&sb, "<span class=\"muted\">");
                sb_addesc(&sb, BAND_LABELS[i]);
                sb_add(&sb, "</span>");
            }
            sb_add(&sb, "</td><td class=\"num\">");
            if (buckets[i] > 0) {
                sb_add(&sb, "<a class=\"link\" href=\"");
                sb_addesc_attr(&sb, lk);
                sb_add(&sb, "\">");
                sb_addint(&sb, buckets[i]);
                sb_add(&sb, "</a>");
            } else {
                sb_addint(&sb, 0);
            }
            sb_add(&sb, "</td><td class=\"num\">");
            sb_addf1(&sb, pct);
            sb_add(&sb, "%</td><td>");
            snprintf(pb, sizeof(pb),
                     "<div style=\"background:var(--paper-2);border:1px solid var(--line);"
                     "border-radius:999px;height:14px;overflow:hidden\">"
                     "<div style=\"width:%.1f%%;height:100%%;background:var(--secondary)\"></div></div>",
                     pct);
            sb_add(&sb, pb);
            sb_add(&sb, "</td></tr>");
        }
        sb_add(&sb, "</tbody></table>");
    }
    sb_add(&sb, "</div>");

    /* 分数段名单：由 ?band=N 触发，数据来自上面已排好序的 rows */
    if (band >= 0) {
        int seq = 0;

        sb_add(&sb, "<div class=\"card\" id=\"band\"><h2>分数段名单<small>");
        sb_addesc(&sb, BAND_LABELS[band]);
        sb_add(&sb, " · ");
        sb_addint(&sb, buckets[band]);
        sb_add(&sb, " 人</small></h2>");

        if (buckets[band] == 0) {
            sb_add(&sb, "<p class=\"muted\" style=\"margin:0\">该分数段目前没有学生。</p>");
        } else {
            sb_add(&sb, "<table><thead><tr><th class=\"num\" style=\"width:60px\">序号</th>"
                        "<th>学号</th><th>姓名</th><th class=\"num\">平时</th>"
                        "<th class=\"num\">期中</th><th class=\"num\">期末</th>"
                        "<th class=\"num\">总评</th><th class=\"num\">绩点</th>"
                        "</tr></thead><tbody>");
            for (i = 0; i < nrows; i++) {
                if (!rows[i].has_total) continue;
                if (band_of(rows[i].total) != band) continue;
                seq++;
                sb_add(&sb, "<tr><td class=\"num\">");
                sb_addint(&sb, seq);
                sb_add(&sb, "</td><td class=\"mono\">");
                sb_addesc(&sb, rows[i].no);
                sb_add(&sb, "</td><td>");
                sb_addesc(&sb, rows[i].name);
                sb_add(&sb, "</td>");
                t_score_val(&sb, rows[i].has_reg, rows[i].regular);
                t_score_val(&sb, rows[i].has_mid, rows[i].mid);
                t_score_val(&sb, rows[i].has_fin, rows[i].fin);
                t_score_val(&sb, 1, rows[i].total);
                sb_add(&sb, "<td class=\"num\">");
                sb_addf1(&sb, gpa_grade_point(rows[i].total, 5.0));
                sb_add(&sb, "</td></tr>");
            }
            sb_add(&sb, "</tbody></table>");
        }

        sb_add(&sb, "<div style=\"margin-top:14px\"><a class=\"btn ghost sm\" href=\"");
        {
            char close_lk[64];
            snprintf(close_lk, sizeof(close_lk), "/teacher/stats/%lld", cid);
            sb_addesc_attr(&sb, close_lk);
        }
        sb_add(&sb, "\">关闭名单</a></div></div>");
    }

    /* 学生总排名：本课程全部选课学生，未录入的也列出来（名次显示为"—"） */
    sb_add(&sb, "<div class=\"card\"><h2>学生总排名"
                "<small>本课程全部选课学生，按总评从高到低；同分并列，未录入排在最后</small></h2>");
    if (nrows == 0) {
        sb_add(&sb, "<p class=\"muted\" style=\"margin:0\">该课程暂无选课学生。</p>");
    } else {
        sb_add(&sb, "<table><thead><tr><th class=\"num\" style=\"width:76px\">名次</th>"
                    "<th>学号</th><th>姓名</th><th class=\"num\">平时</th>"
                    "<th class=\"num\">期中</th><th class=\"num\">期末</th>"
                    "<th class=\"num\">总评</th><th class=\"num\">绩点</th>"
                    "<th>成绩类型</th><th>状态</th></tr></thead><tbody>");
        for (i = 0; i < nrows; i++) {
            sb_add(&sb, "<tr><td class=\"num\">");
            if (rows[i].rank > 0) {
                char rk[32];
                snprintf(rk, sizeof(rk), "第 %d 名", rows[i].rank);
                sb_addesc(&sb, rk);
            } else {
                sb_add(&sb, "<span class=\"muted\">—</span>");
            }
            sb_add(&sb, "</td><td class=\"mono\">");
            sb_addesc(&sb, rows[i].no);
            sb_add(&sb, "</td><td>");
            sb_addesc(&sb, rows[i].name);
            sb_add(&sb, "</td>");
            t_score_val(&sb, rows[i].has_reg, rows[i].regular);
            t_score_val(&sb, rows[i].has_mid, rows[i].mid);
            t_score_val(&sb, rows[i].has_fin, rows[i].fin);
            t_score_val(&sb, rows[i].has_total, rows[i].total);
            sb_add(&sb, "<td class=\"num\">");
            if (!rows[i].has_total) sb_add(&sb, "<span class=\"muted\">—</span>");
            else sb_addf1(&sb, gpa_grade_point(rows[i].total, 5.0));
            sb_add(&sb, "</td>");
            view_attempt_cell(&sb, rows[i].attempt);
            sb_add(&sb, "<td>");
            view_score_status(&sb, rows[i].has_total, rows[i].total);
            sb_add(&sb, "</td></tr>");
        }
        sb_add(&sb, "</tbody></table>");
        sb_add(&sb, "<div class=\"muted\" style=\"margin-top:12px\">"
                    "排名只在本课程内比较；跨课程的班级/专业/年级排名见学生端「学业分析」。"
                    "状态为「不正常」即该生该课程总评低于 60 分。</div>");
    }
    sb_add(&sb, "</div>");

    /* 底部只保留"返回课程列表"。返回成绩录入的入口已由顶部返回条提供，
     * 两处重复会让页面看起来像有两个同样的出口。 */
    sb_add(&sb, "<a class=\"btn ghost\" href=\"/teacher\">返回课程列表</a>");

    free(rows);
    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

/* ---------- 教师端：成绩检索 ---------- */

/* 成绩单元格：空值显示破折号，不能显示成 0.0——那会被误读为"考了 0 分" */
static void t_score_cell(strbuf *sb, sqlite3_stmt *q, int col)
{
    sb_add(sb, "<td class=\"num\">");
    if (sq_col_isnull(q, col)) sb_add(sb, "—");
    else sb_addf1(sb, sq_col_double(q, col));
    sb_add(sb, "</td>");
}

/* 单个学生的成绩明细。范围严格限定为 c.teacher_id = tid，
 * 换一个学号也看不到别的老师课程的成绩。 */
static void search_detail(strbuf *sb, sqlite3 *db, long long tid, long long sid,
                          const char *no, const char *name,
                          const char *klass, const char *major)
{
    sqlite3_stmt *q = NULL;
    int courses = 0, fails = 0;
    double credit_sum = 0.0, point_sum = 0.0, best = -1.0;
    char buf[64];

    sb_add(sb, "<div class=\"card\"><h2>");
    sb_addesc(sb, name);
    sb_add(sb, "<small>");
    sb_addesc(sb, no);
    sb_add(sb, " · ");
    sb_addesc(sb, klass);
    sb_add(sb, " · ");
    sb_addesc(sb, major);
    sb_add(sb, "</small></h2>");

    if (sq_prepare(db,
        "SELECT c.code, c.name, c.semester, c.credit, g.attempt,"
        " g.regular_score, g.midterm_score, g.final_score, g.total_score "
        "FROM enrollments e "
        "JOIN courses c ON c.id = e.course_id "
        "LEFT JOIN grades g ON g.id = (SELECT g2.id FROM grades g2 "
        "   WHERE g2.enrollment_id = e.id ORDER BY g2.total_score DESC, g2.id DESC LIMIT 1) "
        "WHERE e.student_id = ? AND c.teacher_id = ? "
        "ORDER BY c.semester DESC, c.code", &q) != 0) {
        view_alert(sb, 2, "查询失败。");
        sb_add(sb, "</div>");
        return;
    }
    sq_bind_int(q, 1, sid);
    sq_bind_int(q, 2, tid);

    sb_add(sb, "<table><thead><tr><th>课程代码</th><th>课程名称</th><th>学期</th>"
               "<th class=\"num\">学分</th><th class=\"num\">平时</th>"
               "<th class=\"num\">期中</th><th class=\"num\">期末</th>"
               "<th class=\"num\">总评</th><th class=\"num\">绩点</th>"
               "<th>成绩类型</th><th>状态</th>"
               "</tr></thead><tbody>");

    while (sq_step(q) == SQ_ROW) {
        int total_null = sq_col_isnull(q, 8);
        const char *attempt = sq_col_text(q, 4);
        double credit = sq_col_double(q, 3);
        double total = sq_col_double(q, 8);

        sb_add(sb, "<tr><td class=\"mono\">");
        sb_addesc(sb, sq_col_text(q, 0));
        sb_add(sb, "</td><td>");
        sb_addesc(sb, sq_col_text(q, 1));
        sb_add(sb, "</td><td>");
        sb_addesc(sb, sq_col_text(q, 2));
        sb_add(sb, "</td><td class=\"num\">");
        sb_addf1(sb, credit);
        sb_add(sb, "</td>");

        t_score_cell(sb, q, 5);
        t_score_cell(sb, q, 6);
        t_score_cell(sb, q, 7);
        t_score_cell(sb, q, 8);

        sb_add(sb, "<td class=\"num\">");
        if (total_null) sb_add(sb, "—");
        else sb_addf1(sb, gpa_grade_point(total, 5.0));
        sb_add(sb, "</td>");
        view_attempt_cell(sb, attempt);
        sb_add(sb, "<td>");
        view_score_status(sb, !total_null, total);
        sb_add(sb, "</td></tr>");

        if (!total_null) {
            courses++;
            credit_sum += credit;
            point_sum += gpa_grade_point(total, 5.0) * credit;
            if (total > best) best = total;
            if (total < 60.0) fails++;
        }
    }
    sq_finalize(q);

    if (courses == 0) {
        sb_add(sb, "<tr><td colspan=\"11\" class=\"muted\" style=\"padding:22px;text-align:center\">"
                   "该学生没有你任教课程的成绩记录</td></tr>");
    }
    sb_add(sb, "</tbody></table></div>");

    if (courses > 0) {
        sb_add(sb, "<div class=\"cards\">");
        snprintf(buf, sizeof(buf), "%d", courses);
        view_stat_card_unit(sb, "已修课程", buf, "门", "你任教范围内");
        snprintf(buf, sizeof(buf), "%.2f", credit_sum > 0 ? point_sum / credit_sum : 0.0);
        view_stat_card(sb, "加权绩点 GPA", buf, "5.0 制");
        snprintf(buf, sizeof(buf), "%.1f", best);
        view_stat_card_unit(sb, "最高总评", buf, "分", "单科最高");
        snprintf(buf, sizeof(buf), "%d", fails);
        view_stat_card_unit(sb, "不及格课程", buf, "门", "总评低于 60 分");
        sb_add(sb, "</div>");
        sb_add(sb, "<div class=\"hint\">GPA 仅按你任教课程计算，不含其他教师课程；"
                   "同一课程有补考或重修时取最高总评。状态为「不正常」表示该课程总评低于 60 分。</div>");
    }
}

void handle_teacher_search(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    char kw[48];
    char pattern[160];
    sqlite3_stmt *q = NULL;
    strbuf sb;

    if (!http_form_field(req, "student_no", kw, sizeof(kw))) kw[0] = '\0';
    str_trim(kw);

    sb_init(&sb);
    view_doc_begin(&sb, "成绩检索", u, "/teacher/search");

    if (tid < 0) {
        view_alert(&sb, 2, "未找到你的教师档案，请联系管理员。");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    sb_add(&sb, "<div class=\"card\"><h2>按学号检索学生成绩</h2>"
                "<form method=\"get\" action=\"/teacher/search\"><div class=\"row\">"
                "<div><label>学号 / 姓名</label>"
                "<input type=\"text\" name=\"student_no\" maxlength=\"40\" "
                "style=\"min-width:240px\" value=\"");
    sb_addesc_attr(&sb, kw);
    sb_add(&sb, "\" placeholder=\"完整学号或片段，如 20210101\"></div>"
                "<div><button class=\"btn\" type=\"submit\">检索</button></div>"
                "</div></form>"
                "<div class=\"hint\">支持模糊匹配。结果只显示该学生在你任教课程中的成绩，"
                "其他教师课程的成绩不会出现。</div></div>");

    if (!kw[0]) {
        sb_add(&sb, "<div class=\"card\"><h2>检索结果</h2>"
                    "<p class=\"muted\" style=\"margin:0\">在上方输入学号后点「检索」。</p></div>");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    snprintf(pattern, sizeof(pattern), "%%%s%%", kw);

    {
        struct cand {
            long long id;
            char no[40];
            char name[64];
            char klass[64];
            char major[64];
        };
        struct cand cs[21];
        int n = 0, i, ok = 1;

        if (sq_prepare(db,
            "SELECT s.id, s.student_no, s.name, IFNULL(cl.name,'—'), IFNULL(cl.major,'—') "
            "FROM students s LEFT JOIN classes cl ON cl.id = s.class_id "
            "WHERE s.student_no LIKE ? OR s.name LIKE ? "
            "ORDER BY s.student_no LIMIT 21", &q) != 0) {
            view_alert(&sb, 2, "检索失败。");
            ok = 0;
        } else {
            sq_bind_text(q, 1, pattern);
            sq_bind_text(q, 2, pattern);
            while (sq_step(q) == SQ_ROW && n < 21) {
                cs[n].id = sq_col_int64(q, 0);
                snprintf(cs[n].no, sizeof(cs[n].no), "%s", sq_col_text(q, 1));
                snprintf(cs[n].name, sizeof(cs[n].name), "%s", sq_col_text(q, 2));
                snprintf(cs[n].klass, sizeof(cs[n].klass), "%s", sq_col_text(q, 3));
                snprintf(cs[n].major, sizeof(cs[n].major), "%s", sq_col_text(q, 4));
                n++;
            }
            sq_finalize(q);
        }

        if (ok && n == 0) {
            sb_add(&sb, "<div class=\"card\"><h2>检索结果</h2>");
            view_alert(&sb, 0, "没有找到学号或姓名匹配的学生，请核对后重试。");
            sb_add(&sb, "</div>");
        } else if (ok && n == 1) {
            search_detail(&sb, db, tid, cs[0].id, cs[0].no, cs[0].name,
                          cs[0].klass, cs[0].major);
        } else if (ok) {
            sb_add(&sb, "<div class=\"card\"><h2>检索结果<small>共 ");
            sb_addint(&sb, n);
            sb_add(&sb, " 人匹配");
            if (n == 21) sb_add(&sb, "，仅显示前 21 条");
            sb_add(&sb, "</small></h2>"
                        "<p class=\"muted\" style=\"margin:-4px 0 12px\">"
                        "匹配到多个学生，点「查看成绩」进入具体某人。</p>"
                        "<table><thead><tr><th>学号</th><th>姓名</th><th>班级</th>"
                        "<th>专业</th><th>操作</th></tr></thead><tbody>");
            for (i = 0; i < n; i++) {
                char href[256], enc[128];
                url_encode(cs[i].no, enc, sizeof(enc));
                snprintf(href, sizeof(href), "/teacher/search?student_no=%s", enc);
                sb_add(&sb, "<tr><td class=\"mono\">");
                sb_addesc(&sb, cs[i].no);
                sb_add(&sb, "</td><td>");
                sb_addesc(&sb, cs[i].name);
                sb_add(&sb, "</td><td>");
                sb_addesc(&sb, cs[i].klass);
                sb_add(&sb, "</td><td>");
                sb_addesc(&sb, cs[i].major);
                sb_add(&sb, "</td><td><a class=\"btn sm ghost\" href=\"");
                sb_addesc_attr(&sb, href);
                sb_add(&sb, "\">查看成绩</a></td></tr>");
            }
            sb_add(&sb, "</tbody></table></div>");
        }
    }

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

/* ---------- 教师端：个人中心 ---------- */

static void render_teacher_profile(const app_ctx *app, const session_user *u,
                                   http_response *res, const char *msg, int msg_kind)
{
    sqlite3 *db = app->db;
    sqlite3_stmt *q = NULL;
    strbuf sb;
    int found = 0;

    sb_init(&sb);
    view_doc_begin(&sb, "个人中心", u, "/teacher/profile");

    if (msg && msg[0]) view_alert(&sb, msg_kind, msg);

    /* prepare / bind / step 分开写：三者挤在一个条件里最容易漏 bind，
     * 漏了以后条件变成 user_id = NULL，页面会只剩一句"未找到档案"。 */
    if (sq_prepare(db,
        "SELECT t.teacher_no, t.name, t.dept, t.phone, t.email, u.username,"
        " (SELECT COUNT(*) FROM courses c WHERE c.teacher_id = t.id),"
        " (SELECT COUNT(DISTINCT c.class_id) FROM courses c"
        "   WHERE c.teacher_id = t.id AND c.class_id IS NOT NULL) "
        "FROM teachers t JOIN users u ON u.id = t.user_id "
        "WHERE t.user_id = ?", &q) == 0) {
        sq_bind_int(q, 1, u->user_id);
        found = (sq_step(q) == SQ_ROW);
    }

    if (found) {
        sb_add(&sb, "<div class=\"card\"><h2>基本信息</h2><div class=\"grid2\">");
        sb_add(&sb, "<div><label>工号</label><div class=\"mono\" style=\"padding:7px 0\">");
        sb_addesc(&sb, sq_col_text(q, 0));
        sb_add(&sb, "</div></div><div><label>姓名</label><div style=\"padding:7px 0\">");
        sb_addesc(&sb, sq_col_text(q, 1));
        sb_add(&sb, "</div></div><div><label>所属院系</label><div style=\"padding:7px 0\">");
        sb_addesc(&sb, sq_col_text(q, 2));
        sb_add(&sb, "</div></div><div><label>登录账号</label><div class=\"mono\" style=\"padding:7px 0\">");
        sb_addesc(&sb, sq_col_text(q, 5));
        sb_add(&sb, "</div></div><div><label>任教课程</label><div style=\"padding:7px 0\">");
        sb_addint(&sb, sq_col_int(q, 6));
        sb_add(&sb, " 门</div></div><div><label>负责班级</label><div style=\"padding:7px 0\">");
        sb_addint(&sb, sq_col_int(q, 7));
        sb_add(&sb, " 个</div></div></div></div>");

        sb_add(&sb, "<div class=\"card\"><h2>联系方式</h2>"
                    "<form method=\"post\" action=\"/teacher/profile\">");
        view_hidden_csrf(&sb, u->csrf);
        sb_add(&sb, "<input type=\"hidden\" name=\"action\" value=\"contact\">"
                    "<div class=\"grid2\">"
                    "<div><label>手机号</label><input type=\"text\" name=\"phone\" maxlength=\"20\" value=\"");
        sb_addesc_attr(&sb, sq_col_text(q, 3));
        sb_add(&sb, "\" placeholder=\"选填\"></div>"
                    "<div><label>电子邮箱</label><input type=\"email\" name=\"email\" maxlength=\"80\" value=\"");
        sb_addesc_attr(&sb, sq_col_text(q, 4));
        sb_add(&sb, "\" placeholder=\"选填\"></div>"
                    "</div><div style=\"margin-top:14px\">"
                    "<button class=\"btn\" type=\"submit\">保存联系方式</button></div></form></div>");

        sb_add(&sb, "<div class=\"card\"><h2>修改密码</h2>"
                    "<form method=\"post\" action=\"/teacher/profile\">");
        view_hidden_csrf(&sb, u->csrf);
        sb_add(&sb, "<input type=\"hidden\" name=\"action\" value=\"password\">"
                    "<div class=\"grid2\" style=\"grid-template-columns:repeat(3,1fr)\">"
                    "<div><label>当前密码</label>"
                    "<input type=\"password\" name=\"old_password\" maxlength=\"128\" autocomplete=\"current-password\"></div>"
                    "<div><label>新密码（至少 6 位）</label>"
                    "<input type=\"password\" name=\"new_password\" maxlength=\"128\" autocomplete=\"new-password\"></div>"
                    "<div><label>确认新密码</label>"
                    "<input type=\"password\" name=\"new_password2\" maxlength=\"128\" autocomplete=\"new-password\"></div>"
                    "</div><div style=\"margin-top:14px\">"
                    "<button class=\"btn\" type=\"submit\">修改密码</button>"
                    "<span class=\"muted\" style=\"margin-left:12px\">修改后所有设备上的登录状态都会失效，需要重新登录</span>"
                    "</div></form></div>");
    } else {
        view_alert(&sb, 2, "未找到你的教师档案，请联系管理员。");
    }
    sq_finalize(q);

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_teacher_profile(const app_ctx *app, const session_user *u,
                            http_request *req, http_response *res)
{
    char msg[256];

    if (http_form_field(req, "ok", msg, sizeof(msg)) && msg[0]) {
        render_teacher_profile(app, u, res, msg, 1);
        return;
    }
    if (http_form_field(req, "err", msg, sizeof(msg)) && msg[0]) {
        render_teacher_profile(app, u, res, msg, 2);
        return;
    }
    render_teacher_profile(app, u, res, "", 0);
}

void handle_teacher_profile_save(const app_ctx *app, const session_user *u,
                                 http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    char action[32];
    char phone[32];
    char email[128];
    char oldpw[128];
    char newpw[128];
    char newpw2[128];
    sqlite3_stmt *st = NULL;

    if (!http_form_field(req, "action", action, sizeof(action))) action[0] = '\0';

    if (strcmp(action, "password") == 0) {
        if (!http_form_field(req, "old_password", oldpw, sizeof(oldpw))) oldpw[0] = '\0';
        if (!http_form_field(req, "new_password", newpw, sizeof(newpw))) newpw[0] = '\0';
        if (!http_form_field(req, "new_password2", newpw2, sizeof(newpw2))) newpw2[0] = '\0';

        if (strlen(newpw) < 6) {
            render_teacher_profile(app, u, res, "新密码至少需要 6 位字符。", 2);
            return;
        }
        if (strcmp(newpw, newpw2) != 0) {
            render_teacher_profile(app, u, res, "两次输入的新密码不一致，请重新输入。", 2);
            return;
        }
        if (strcmp(newpw, oldpw) == 0) {
            render_teacher_profile(app, u, res, "新密码不能与当前密码相同。", 2);
            return;
        }
        {
            int rc = session_change_password(db, u->user_id, oldpw, newpw, app->cfg.pbkdf2_iters);
            if (rc == 1) {
                render_teacher_profile(app, u, res, "当前密码不正确。", 2);
                return;
            }
            if (rc != 0) {
                render_teacher_profile(app, u, res, "修改失败，请稍后重试。", 2);
                return;
            }
        }
        db_audit(db, u->user_id, u->username, "修改密码", "", "", req->ip);
        http_res_cookie(res, "sid=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0");
        {
            char loc[256], enc[160];
            url_encode("密码已修改，请重新登录", enc, sizeof(enc));
            snprintf(loc, sizeof(loc), "/login?ok=%s", enc);
            http_res_redirect(res, loc);
        }
        return;
    }

    if (!http_form_field(req, "phone", phone, sizeof(phone))) phone[0] = '\0';
    if (!http_form_field(req, "email", email, sizeof(email))) email[0] = '\0';
    str_trim(phone);
    str_trim(email);

    if (strlen(phone) > 20 || strlen(email) > 80) {
        render_teacher_profile(app, u, res, "联系方式过长。", 2);
        return;
    }

    if (sq_prepare(db, "UPDATE teachers SET phone=?, email=? WHERE user_id=?", &st) == 0) {
        sq_bind_text(st, 1, phone);
        sq_bind_text(st, 2, email);
        sq_bind_int(st, 3, u->user_id);
        sq_step(st);
        sq_finalize(st);
    }
    db_audit(db, u->user_id, u->username, "更新联系方式", "", "", req->ip);
    {
        char loc[256], enc[160];
        url_encode("联系方式已保存", enc, sizeof(enc));
        snprintf(loc, sizeof(loc), "/teacher/profile?ok=%s", enc);
        http_res_redirect(res, loc);
    }
}
