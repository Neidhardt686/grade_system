/* gpa.h - 绩点与排名计算
 *
 * 口径（用户确认）：
 *   总评 = 平时 × 30% + 期末 × 70%（权重存在 system_config，改动不需重编译）
 *   绩点 = 总评/10 - 5，总评不足 60 记 0，上限 5.0
 *   加权 GPA = Σ(绩点 × 学分) / Σ学分
 *   同一门课有多次记录（正考/补考/重修）时取最高总评
 *   排名：并列同名次（1、2、2、4），分班级 / 专业 / 年级三级
 */
#ifndef GS_GPA_H
#define GS_GPA_H

#include "sqlite_api.h"

typedef struct {
    long long student_id;
    long long class_id;
    char  student_no[32];
    char  name[96];
    char  class_name[64];
    char  major[96];
    int   grade_year;

    double gpa;          /* 加权绩点 */
    double avg_score;    /* 各科总评的算术平均 */
    double credits;      /* 已修学分合计 */
    double earned;       /* 及格课程学分合计 */
    int    course_count;
    int    fail_count;

    int    class_rank;
    int    major_rank;
    int    grade_rank;
} student_stat;

/* 计算全体学生统计。成功 0，失败 -1。调用方负责 free(*out)。 */
int gpa_compute_all(sqlite3 *db, student_stat **out, int *count);

/* 单科绩点 */
double gpa_grade_point(double total_score, double scale);

/* 总评 = 平时*wr + 期末*wf，任一缺考返回 NaN */
double gpa_total(double regular, double final_score, double wr, double wf);

#endif /* GS_GPA_H */
