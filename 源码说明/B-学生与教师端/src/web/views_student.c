/* views_student.c - 学生端：成绩查询 / 学业分析 / 个人中心 */
#include "views.h"
#include "appctx.h"
#include "db.h"
#include "gpa.h"
#include "strbuf.h"
#include "xstr.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long long my_student_id(sqlite3 *db, long long uid)
{
    sqlite3_stmt *st = NULL;
    long long sid = -1;

    if (sq_prepare(db, "SELECT id FROM students WHERE user_id=?", &st) != 0) return -1;
    sq_bind_int(st, 1, uid);
    if (sq_step(st) == SQ_ROW) sid = sq_col_int64(st, 0);
    sq_finalize(st);
    return sid;
}

static void score_cell(strbuf *sb, sqlite3_stmt *st, int col)
{
    if (sq_col_isnull(st, col)) {
        sb_add(sb, "<td class=\"num muted\">—</td>");
        return;
    }
    sb_add(sb, "<td class=\"num\">");
    sb_addf1(sb, sq_col_double(st, col));
    sb_add(sb, "</td>");
}

void handle_student_grades(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long sid = my_student_id(db, u->user_id);
    char semester[64];
    char kw[128];
    char like[160];
    int has_sem, has_kw;
    sqlite3_stmt *q = NULL;
    strbuf sb;
    strbuf sql;
    double credit_sum = 0.0, point_sum = 0.0;
    int n = 0, fails = 0;
    sqlite3_stmt *sem_q = NULL;

    sb_init(&sb);
    sb_init(&sql);

    if (sid < 0) {
        view_doc_begin(&sb, "我的成绩", u, "/student");
        view_alert(&sb, 2, "未找到你的学籍信息，请联系管理员。");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        sb_free(&sql);
        return;
    }

    has_sem = http_form_field(req, "semester", semester, sizeof(semester)) && semester[0];
    has_kw  = http_form_field(req, "kw", kw, sizeof(kw)) && kw[0];
    str_trim(semester);
    str_trim(kw);

    view_doc_begin(&sb, "我的成绩", u, "/student");

    /* 筛选条 */
    sb_add(&sb, "<div class=\"card\"><h2>成绩查询</h2><form method=\"get\" action=\"/student\">"
                "<div class=\"row\">"
                "<div><label>学期</label><select name=\"semester\" style=\"min-width:170px\">"
                "<option value=\"\">全部学期</option>");
    if (sq_prepare(db,
            "SELECT DISTINCT c.semester FROM enrollments e JOIN courses c ON c.id=e.course_id "
            "WHERE e.student_id=? ORDER BY c.semester DESC", &sem_q) == 0) {
        sq_bind_int(sem_q, 1, sid);
        while (sq_step(sem_q) == SQ_ROW) {
            const char *s = sq_col_text(sem_q, 0);
            sb_add(&sb, "<option value=\"");
            sb_addesc_attr(&sb, s);
            sb_add(&sb, "\"");
            if (has_sem && strcmp(s, semester) == 0) sb_add(&sb, " selected");
            sb_add(&sb, ">");
            sb_addesc(&sb, s);
            sb_add(&sb, "</option>");
        }
        sq_finalize(sem_q);
    }
    sb_add(&sb, "</select></div>"
                "<div><label>课程名称（支持模糊）</label>"
                "<input type=\"text\" name=\"kw\" value=\"");
    sb_addesc_attr(&sb, has_kw ? kw : "");
    sb_add(&sb, "\" placeholder=\"如：数据结构\" style=\"width:220px\"></div>"
                "<div><button class=\"btn\" type=\"submit\">查询</button></div>"
                "</div></form></div>");

    /* 拼查询：SQL 结构固定，取值全部走绑定。
     * 第 10 列是该课程的"课程均分"：同一门课全部选课学生各自最高总评的平均值，
     * 用于学生横向对照——跨课程混合的算术平均没有可比性，所以不再提供。 */
    sb_add(&sql,
        "SELECT c.code, c.name, c.credit, c.semester, c.hours, g.attempt,"
        " g.regular_score, g.midterm_score, g.final_score, g.total_score,"
        " (SELECT SUM(gx.total_score) / COUNT(gx.total_score) "
        "  FROM enrollments e2 JOIN grades gx ON gx.id = "
        "    (SELECT g3.id FROM grades g3 WHERE g3.enrollment_id = e2.id "
        "      ORDER BY g3.total_score DESC, g3.id DESC LIMIT 1) "
        "  WHERE e2.course_id = c.id) "
        "FROM enrollments e "
        "JOIN courses c ON c.id = e.course_id "
        "JOIN grades g ON g.id = (SELECT g2.id FROM grades g2 WHERE g2.enrollment_id = e.id "
        "  ORDER BY g2.total_score DESC, g2.id DESC LIMIT 1) "
        "WHERE e.student_id = ? ");
    if (has_sem) sb_add(&sql, "AND c.semester = ? ");
    if (has_kw)  sb_add(&sql, "AND c.name LIKE ? ");
    sb_add(&sql, "ORDER BY c.semester DESC, c.name");

    sb_add(&sb, "<div class=\"card\"><h2>成绩明细");
    sb_add(&sb, "<small>补考/重修多次成绩取最高一次</small></h2>");

    if (sq_prepare(db, sb_str(&sql), &q) != 0) {
        view_alert(&sb, 2, "查询失败，请联系管理员。");
        sb_add(&sb, "</div>");
        view_doc_end(&sb);
        http_res_html(res, 500, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        sb_free(&sql);
        return;
    }
    sq_bind_int(q, 1, sid);
    {
        int idx = 2;
        if (has_sem) { sq_bind_text(q, idx++, semester); }
        if (has_kw) {
            snprintf(like, sizeof(like), "%%%s%%", kw);
            sq_bind_text(q, idx++, like);
        }
    }

    sb_add(&sb, "<table><thead><tr>"
                "<th>课程代码</th><th>课程名称</th><th class=\"num\">学分</th>"
                "<th>学期</th><th class=\"num\">平时</th><th class=\"num\">期中</th>"
                "<th class=\"num\">期末</th><th class=\"num\">总评</th>"
                "<th class=\"num\">课程均分</th><th class=\"num\">与均分差</th>"
                "<th class=\"num\">绩点</th><th>成绩类型</th><th>状态</th>"
                "</tr></thead><tbody>");

    while (sq_step(q) == SQ_ROW) {
        const char *attempt = sq_col_text(q, 5);
        double credit = sq_col_double(q, 2);
        int total_null = sq_col_isnull(q, 9);
        double total = sq_col_double(q, 9);
        int avg_null = sq_col_isnull(q, 10);
        double course_avg = sq_col_double(q, 10);

        sb_add(&sb, "<tr><td class=\"mono\">");
        sb_addesc(&sb, sq_col_text(q, 0));
        sb_add(&sb, "</td><td>");
        sb_addesc(&sb, sq_col_text(q, 1));
        sb_add(&sb, "</td><td class=\"num\">");
        sb_addf1(&sb, credit);
        sb_add(&sb, "</td><td>");
        sb_addesc(&sb, sq_col_text(q, 3));
        sb_add(&sb, "</td>");

        score_cell(&sb, q, 6);
        score_cell(&sb, q, 7);
        score_cell(&sb, q, 8);
        score_cell(&sb, q, 9);

        /* 课程均分 */
        sb_add(&sb, "<td class=\"num muted\">");
        if (avg_null) sb_add(&sb, "—");
        else sb_addf1(&sb, course_avg);
        sb_add(&sb, "</td>");

        /* 与均分差：高于均分标绿、低于标红，差距小于 0.05 视为持平 */
        sb_add(&sb, "<td class=\"num\">");
        if (avg_null || total_null) {
            sb_add(&sb, "<span class=\"muted\">—</span>");
        } else {
            double d = total - course_avg;
            char dbuf[24];
            if (d >= 0.05) {
                snprintf(dbuf, sizeof(dbuf), "+%.1f", d);
                sb_add(&sb, "<span class=\"badge b-ok\">");
            } else if (d <= -0.05) {
                snprintf(dbuf, sizeof(dbuf), "%.1f", d);
                sb_add(&sb, "<span class=\"badge b-bad\">");
            } else {
                snprintf(dbuf, sizeof(dbuf), "持平");
                sb_add(&sb, "<span class=\"badge b-info\">");
            }
            sb_addesc(&sb, dbuf);
            sb_add(&sb, "</span>");
        }
        sb_add(&sb, "</td>");

        sb_add(&sb, "<td class=\"num\">");
        if (total_null) sb_add(&sb, "—");
        else sb_addf1(&sb, gpa_grade_point(total, 5.0));
        sb_add(&sb, "</td>");
        /* 成绩类型：这条记录是正考还是补考/重修（信息保留）
         * 状态：这门课过没过，< 60 即"不正常" */
        view_attempt_cell(&sb, attempt);
        sb_add(&sb, "<td>");
        view_score_status(&sb, !total_null, total);
        sb_add(&sb, "</td></tr>");

        if (!total_null) {
            n++;
            credit_sum += credit;
            point_sum += gpa_grade_point(total, 5.0) * credit;
            if (total < 60.0) fails++;
        }
    }
    sq_finalize(q);

    if (n == 0) {
        sb_add(&sb, "<tr><td colspan=\"13\" class=\"muted\" style=\"padding:24px;text-align:center\">"
                    "没有符合条件的成绩记录</td></tr>");
    }
    sb_add(&sb, "</tbody></table>");
    sb_add(&sb, "<div class=\"muted\" style=\"margin-top:12px\">"
                "课程均分 = 该课程全部选课学生的最高总评平均；"
                "「与均分差」为正说明高于班级平均；"
                "状态为「不正常」即该课程总评低于 60 分。</div>");
    sb_add(&sb, "</div>");

    /* 汇总（随筛选条件变化） */
    {
        char buf[64];
        sb_add(&sb, "<div class=\"cards\">");
        if (credit_sum > 0.0) {
            snprintf(buf, sizeof(buf), "%.2f", point_sum / credit_sum);
            view_stat_card(&sb, "加权绩点 GPA", buf, "5.0 制，按学分加权");
        } else {
            view_stat_card(&sb, "加权绩点 GPA", "—", "暂无成绩");
        }
        snprintf(buf, sizeof(buf), "%d", n);
        view_stat_card(&sb, "课程门数", buf, "当前筛选范围");
        snprintf(buf, sizeof(buf), "%d", fails);
        view_stat_card(&sb, "不及格门数", buf, fails > 0 ? "建议尽快参加补考" : "状态良好");
        sb_add(&sb, "</div>");
    }

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
    sb_free(&sql);
}

void handle_student_stats(const app_ctx *app, const session_user *u,
                          http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long sid = my_student_id(db, u->user_id);
    student_stat *arr = NULL;
    int n = 0, i, me = -1;
    int class_total = 0, major_total = 0, grade_total = 0;
    strbuf sb;
    char buf[128];
    char hint[160];

    (void)req;
    sb_init(&sb);
    view_doc_begin(&sb, "学业分析", u, "/student/stats");

    if (sid < 0 || gpa_compute_all(db, &arr, &n) != 0) {
        view_alert(&sb, 2, "无法计算学业数据，请联系管理员。");
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    for (i = 0; i < n; i++) {
        if (arr[i].student_id == sid) { me = i; break; }
    }

    if (me < 0) {
        view_alert(&sb, 2, "未找到你的学业记录。");
        free(arr);
        view_doc_end(&sb);
        http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
        sb_free(&sb);
        return;
    }

    /* 统计三个排名维度的分母（总人数） */
    class_total = major_total = grade_total = 0;
    for (i = 0; i < n; i++) {
        if (arr[i].class_id == arr[me].class_id) class_total++;
        if (strcmp(arr[i].major, arr[me].major) == 0) major_total++;
        if (arr[i].grade_year == arr[me].grade_year) grade_total++;
    }

    sb_add(&sb, "<div class=\"card\"><h2>学业概况");
    sb_add(&sb, "<small>");
    sb_addesc(&sb, arr[me].class_name);
    sb_add(&sb, " · ");
    sb_addesc(&sb, arr[me].major);
    sb_add(&sb, "</small></h2><div class=\"cards\">");

    snprintf(buf, sizeof(buf), "%.2f", arr[me].gpa);
    view_stat_card(&sb, "加权绩点 GPA", buf, "5.0 制");

    snprintf(buf, sizeof(buf), "%.1f / %.1f", arr[me].earned, arr[me].credits);
    view_stat_card(&sb, "已获学分", buf, "及格课程 / 已修课程");

    /* 排名卡只放数字，分母与口径写在脚注里：
     * "第 9 名 / 10 人" 这种复合串在窄卡片里会折行，反而不如一个大数字清楚。 */
    snprintf(buf, sizeof(buf), "%d", arr[me].class_rank);
    snprintf(hint, sizeof(hint), "共 %d 人 · 并列同名次", class_total);
    view_stat_card(&sb, "班级排名", buf, hint);

    snprintf(buf, sizeof(buf), "%d", arr[me].major_rank);
    snprintf(hint, sizeof(hint), "共 %d 人 · %s", major_total, arr[me].major);
    view_stat_card(&sb, "专业排名", buf, hint);

    snprintf(buf, sizeof(buf), "%d", arr[me].grade_rank);
    snprintf(hint, sizeof(hint), "共 %d 人 · 同年级全部专业", grade_total);
    view_stat_card(&sb, "年级排名", buf, hint);

    sb_add(&sb, "</div></div>");

    if (arr[me].fail_count > 0) {
        snprintf(buf, sizeof(buf), "学业预警：你有 %d 门课程总评不及格，请尽快联系任课教师安排补考。",
                 arr[me].fail_count);
        view_alert(&sb, 2, buf);
    } else {
        view_alert(&sb, 1, "学业状态良好，暂无不及格课程。");
    }

    /* 学业预警判定说明 */
    sb_add(&sb, "<div class=\"card\"><h2>计算口径说明</h2>");
    sb_add(&sb, "<table><tbody>"
        "<tr><td style=\"width:150px\" class=\"muted\">总评成绩</td>"
        "<td>平时成绩 × 30% + 期末成绩 × 70%</td></tr>"
        "<tr><td class=\"muted\">单科绩点</td>"
        "<td>总评 ÷ 10 − 5，总评低于 60 分记 0 分，上限 5.0</td></tr>"
        "<tr><td class=\"muted\">加权 GPA</td>"
        "<td>Σ(单科绩点 × 学分) ÷ Σ学分</td></tr>"
        "<tr><td class=\"muted\">多次成绩</td>"
        "<td>同一课程有正考与补考/重修记录时，取最高总评参与计算</td></tr>"
        "<tr><td class=\"muted\">排名规则</td>"
        "<td>绩点高者名次靠前；绩点相同并列同名次（如 1、2、2、4）</td></tr>"
        "<tr><td class=\"muted\">单科强弱对照</td>"
        "<td>「我的成绩」页每门课都给出该课程均分及你的差值，用于判断单科相对水平</td></tr>"
        "</tbody></table></div>");

    free(arr);
    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

static void render_profile(const app_ctx *app, const session_user *u,
                           http_response *res, const char *msg, int msg_kind)
{
    sqlite3 *db = app->db;
    sqlite3_stmt *q = NULL;
    strbuf sb;

    sb_init(&sb);
    view_doc_begin(&sb, "个人中心", u, "/student/profile");

    if (msg && msg[0]) view_alert(&sb, msg_kind, msg);

    /* 注意：这里必须绑定 user_id。曾漏掉这一句，导致条件变成 user_id = NULL，
     * 永远查不到行，整页只显示"未找到你的学籍档案"，连修改密码卡片都不渲染。 */
    if (sq_prepare(db,
        "SELECT s.student_no, s.name, cl.name, cl.major, cl.grade_year, s.phone, s.email "
        "FROM students s JOIN classes cl ON cl.id = s.class_id WHERE s.user_id = ?", &q) == 0
        && sq_bind_int(q, 1, u->user_id) == 0
        && sq_step(q) == SQ_ROW) {

        sb_add(&sb, "<div class=\"card\"><h2>基本信息</h2><div class=\"grid2\">");
        sb_add(&sb, "<div><label>学号</label><div class=\"mono\" style=\"padding:7px 0\">");
        sb_addesc(&sb, sq_col_text(q, 0));
        sb_add(&sb, "</div></div><div><label>姓名</label><div style=\"padding:7px 0\">");
        sb_addesc(&sb, sq_col_text(q, 1));
        sb_add(&sb, "</div></div><div><label>班级</label><div style=\"padding:7px 0\">");
        sb_addesc(&sb, sq_col_text(q, 2));
        sb_add(&sb, "</div></div><div><label>专业</label><div style=\"padding:7px 0\">");
        sb_addesc(&sb, sq_col_text(q, 3));
        sb_add(&sb, "</div></div><div><label>年级</label><div style=\"padding:7px 0\">");
        sb_addint(&sb, sq_col_int(q, 4));
        sb_add(&sb, " 级</div></div></div></div>");

        sb_add(&sb, "<div class=\"card\"><h2>联系方式</h2>"
                    "<form method=\"post\" action=\"/student/profile\">");
        view_hidden_csrf(&sb, u->csrf);
        sb_add(&sb, "<div class=\"grid2\">"
                    "<div><label>手机号</label><input type=\"text\" name=\"phone\" maxlength=\"20\" value=\"");
        sb_addesc_attr(&sb, sq_col_text(q, 5));
        sb_add(&sb, "\" placeholder=\"选填\"></div>"
                    "<div><label>电子邮箱</label><input type=\"email\" name=\"email\" maxlength=\"80\" value=\"");
        sb_addesc_attr(&sb, sq_col_text(q, 6));
        sb_add(&sb, "\" placeholder=\"选填\"></div>"
                    "</div><div style=\"margin-top:14px\">"
                    "<button class=\"btn\" type=\"submit\">保存联系方式</button></div></form></div>");

        sb_add(&sb, "<div class=\"card\"><h2>修改密码</h2>"
                    "<form method=\"post\" action=\"/student/profile\">");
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
        view_alert(&sb, 2, "未找到你的学籍档案，请联系管理员。");
    }
    sq_finalize(q);

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_student_profile(const app_ctx *app, const session_user *u,
                            http_request *req, http_response *res)
{
    char msg[256];
    int kind = 1;

    if (http_form_field(req, "ok", msg, sizeof(msg)) && msg[0]) {
        render_profile(app, u, res, msg, 1);
        return;
    }
    if (http_form_field(req, "err", msg, sizeof(msg)) && msg[0]) {
        render_profile(app, u, res, msg, 2);
        return;
    }
    (void)kind;
    render_profile(app, u, res, "", 0);
}

void handle_student_profile_save(const app_ctx *app, const session_user *u,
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
            render_profile(app, u, res, "新密码至少需要 6 位字符。", 2);
            return;
        }
        /* 二次确认：密码输错是"改完就登不进去"的事故，必须前端就挡住 */
        if (strcmp(newpw, newpw2) != 0) {
            render_profile(app, u, res, "两次输入的新密码不一致，请重新输入。", 2);
            return;
        }
        if (strcmp(newpw, oldpw) == 0) {
            render_profile(app, u, res, "新密码不能与当前密码相同。", 2);
            return;
        }
        {
            int rc = session_change_password(db, u->user_id, oldpw, newpw, app->cfg.pbkdf2_iters);
            if (rc == 1) {
                render_profile(app, u, res, "当前密码不正确。", 2);
                return;
            }
            if (rc != 0) {
                render_profile(app, u, res, "修改失败，请稍后重试。", 2);
                return;
            }
        }
        db_audit(db, u->user_id, u->username, "修改密码", "", "", req->ip);
        /* 密码改动后旧会话已失效，直接回登录页 */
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
        render_profile(app, u, res, "联系方式过长。", 2);
        return;
    }

    if (sq_prepare(db, "UPDATE students SET phone=?, email=? WHERE user_id=?", &st) == 0) {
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
        snprintf(loc, sizeof(loc), "/student/profile?ok=%s", enc);
        http_res_redirect(res, loc);
    }
}
