/* gpa.c */
#include "gpa.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

double gpa_grade_point(double total_score, double scale)
{
    double p;

    if (scale <= 0.0) scale = 5.0;
    if (isnan(total_score)) return 0.0;
    if (total_score < 60.0) return 0.0;

    p = total_score / 10.0 - 5.0;
    if (p < 0.0) p = 0.0;
    if (p > scale) p = scale;
    return p;
}

double gpa_total(double regular, double final_score, double wr, double wf)
{
    if (isnan(regular) || isnan(final_score)) return NAN;
    return regular * wr + final_score * wf;
}

/* 取某学生每门课的最高总评，累加学分与绩点 */
static void compute_one(sqlite3 *db, student_stat *st, double scale)
{
    sqlite3_stmt *q = NULL;
    double point_sum = 0.0;
    double score_sum = 0.0;
    int    n = 0;
    int    fails = 0;

    st->gpa = 0.0;
    st->avg_score = 0.0;
    st->credits = 0.0;
    st->earned = 0.0;
    st->course_count = 0;
    st->fail_count = 0;

    if (sq_prepare(db,
            "SELECT c.credit, g.total_score "
            "FROM enrollments e "
            "JOIN courses c ON c.id = e.course_id "
            "JOIN grades g ON g.id = ("
            "  SELECT g2.id FROM grades g2 WHERE g2.enrollment_id = e.id "
            "  ORDER BY g2.total_score DESC, g2.id DESC LIMIT 1) "
            "WHERE e.student_id = ?", &q) != 0)
        return;

    sq_bind_int(q, 1, st->student_id);

    while (sq_step(q) == SQ_ROW) {
        double credit = sq_col_double(q, 0);
        double total;

        if (sq_col_isnull(q, 1)) continue;
        total = sq_col_double(q, 1);

        n++;
        score_sum += total;
        st->credits += credit;
        point_sum += gpa_grade_point(total, scale) * credit;

        if (total >= 60.0) {
            st->earned += credit;
        } else {
            fails++;
        }
    }
    sq_finalize(q);

    st->course_count = n;
    st->fail_count = fails;
    if (st->credits > 0.0) st->gpa = point_sum / st->credits;
    if (n > 0) st->avg_score = score_sum / (double)n;
}

/* 并列同名次：名次 = 1 + 同组中绩点严格高于自己的人数 */
static int same_group(const student_stat *a, const student_stat *b, int which)
{
    if (which == 0) return a->class_id == b->class_id;
    if (which == 1) return strcmp(a->major, b->major) == 0;
    return a->grade_year == b->grade_year;
}

static void assign_rank(student_stat *arr, int n, int which)
{
    int i, j;

    for (i = 0; i < n; i++) {
        int rank = 1;
        for (j = 0; j < n; j++) {
            if (i == j) continue;
            if (!same_group(&arr[i], &arr[j], which)) continue;
            if (arr[j].gpa > arr[i].gpa + 1e-9) rank++;
        }
        if (which == 0) arr[i].class_rank = rank;
        else if (which == 1) arr[i].major_rank = rank;
        else arr[i].grade_rank = rank;
    }
}

int gpa_compute_all(sqlite3 *db, student_stat **out, int *count)
{
    sqlite3_stmt *q = NULL;
    student_stat *arr = NULL;
    int cap = 0;
    int n = 0;
    double scale;

    if (!out || !count) return -1;
    *out = NULL;
    *count = 0;

    scale = 5.0;
    {
        sqlite3_stmt *c = NULL;
        if (sq_prepare(db, "SELECT value FROM system_config WHERE key='gpa_scale'", &c) == 0) {
            if (sq_step(c) == SQ_ROW) {
                const char *v = sq_col_text(c, 0);
                if (v && *v) scale = atof(v);
            }
            sq_finalize(c);
        }
        if (scale <= 0.0) scale = 5.0;
    }

    if (sq_prepare(db,
            "SELECT s.id, s.class_id, s.student_no, s.name, cl.name, cl.major, cl.grade_year "
            "FROM students s JOIN classes cl ON cl.id = s.class_id "
            "ORDER BY s.class_id, s.student_no", &q) != 0)
        return -1;

    while (sq_step(q) == SQ_ROW) {
        if (n == cap) {
            int ncap = cap ? cap * 2 : 32;
            student_stat *tmp = (student_stat *)realloc(arr, (size_t)ncap * sizeof(*arr));
            if (!tmp) {
                sq_finalize(q);
                free(arr);
                return -1;
            }
            arr = tmp;
            cap = ncap;
        }
        memset(&arr[n], 0, sizeof(arr[n]));
        arr[n].student_id = sq_col_int64(q, 0);
        arr[n].class_id   = sq_col_int64(q, 1);
        snprintf(arr[n].student_no, sizeof(arr[n].student_no), "%s", sq_col_text(q, 2));
        snprintf(arr[n].name, sizeof(arr[n].name), "%s", sq_col_text(q, 3));
        snprintf(arr[n].class_name, sizeof(arr[n].class_name), "%s", sq_col_text(q, 4));
        snprintf(arr[n].major, sizeof(arr[n].major), "%s", sq_col_text(q, 5));
        arr[n].grade_year = sq_col_int(q, 6);
        n++;
    }
    sq_finalize(q);

    {
        int i;
        for (i = 0; i < n; i++) compute_one(db, &arr[i], scale);
    }

    assign_rank(arr, n, 0);
    assign_rank(arr, n, 1);
    assign_rank(arr, n, 2);

    *out = arr;
    *count = n;
    return 0;
}
