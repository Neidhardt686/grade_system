/* grade_sheet.h - 导入业务层：表格 → 待写入的成绩行
 *
 * 这一层负责三件事，都不涉及 HTTP 和 HTML：
 *   1. 认出表头，把列名映射到"学号/平时/期中/期末/补考"（列顺序可以乱）
 *   2. 逐行校验，把问题写进 row->err（越界、缺学号、重复）
 *   3. 与课程选课名单比对，拒绝把别班学生写进本课程
 */
#ifndef GS_GRADE_SHEET_H
#define GS_GRADE_SHEET_H

#include "sheet.h"
#include "sqlite_api.h"

#include <stddef.h>

/* 四个分数列的下标，顺序固定 */
#define GS_COL_REG   0
#define GS_COL_MID   1
#define GS_COL_FIN   2
#define GS_COL_MK    3

typedef struct {
    int    xrow;           /* 文件中的行号，报错时告诉教师改哪一行 */
    char   no[32];
    char   name[96];
    double v[4];
    int    has[4];
    long long eid;         /* 匹配到的选课记录；0 = 没匹配上 */
    char   err[128];       /* 本行问题；空串表示没问题 */
    int    skip;           /* 整行没有任何成绩，跳过不写 */
} gs_row;

typedef struct {
    gs_row *rows;
    int  n;
    int  ok_n;             /* 可写入的行数 */
    int  bad_n;            /* 有错的行数 */
    int  skip_n;           /* 无成绩而跳过的行数 */
    int  missing_n;        /* 名单里有、文件里没有的学生数 */
    int  header_row;       /* 表头所在行号；0 表示按默认列序解析 */
    char err[256];         /* 整表级错误 */
} gs_sheet;

/* 成功返回 0（行级问题在 rows[].err 里）；返回 -1 时 out->err 是原因。 */
int  gs_build(sqlite3 *db, long long course_id, const sheet_grid *g, gs_sheet *out);
void gs_free(gs_sheet *gs);

#endif /* GS_GRADE_SHEET_H */
