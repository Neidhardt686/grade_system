/* sheet.h - 把 xlsx / csv 读成统一的二维文本网格
 *
 * 上一层（grade_sheet）只关心"第几行第几列是什么文本"，不关心来源格式。
 * 单元格一律存成文本：xlsx 里的数字单元格也转成文本，避免学号
 * （20210101 这种）在浮点格式化里被写坏。
 */
#ifndef GS_SHEET_H
#define GS_SHEET_H

#include <stddef.h>

#define SHEET_MAX_ROWS 1000
#define SHEET_MAX_COLS 24
#define SHEET_CELL_MAX 48

typedef struct {
    int  rows;                                  /* 有效行数 */
    int  cols;                                  /* 出现过的最大列数 */
    int  row_label[SHEET_MAX_ROWS];             /* 对应 Excel/文件里的行号 */
    char cell[SHEET_MAX_ROWS][SHEET_MAX_COLS][SHEET_CELL_MAX];
} sheet_grid;

/* 按内容自动识别：PK 头走 xlsx，其余按纯文本（csv/tsv）解析。
 * 成功 0，失败 -1 并写 err（面向用户的中文原因）。 */
int  sheet_load(const unsigned char *data, size_t len,
                sheet_grid *g, char *err, size_t errcap);

const char *sheet_cell(const sheet_grid *g, int r, int c);

/* 写一个单元格，超长截断（不含省略号，调用方自己保证语义） */
void sheet_set_cell(sheet_grid *g, int r, int c, const char *text);

/* 行是否整行为空 */
int sheet_row_empty(const sheet_grid *g, int r);

#endif /* GS_SHEET_H */
