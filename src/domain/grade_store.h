/* grade_store.h - 成绩落库（手填表单与 Excel 导入共用）
 *
 * 为什么单独抽出来：录入页和导入页写的是同一张表、同一套规则
 * （正考一条、补考/重修一条、总评按权重算）。如果两边各写一份，
 * 早晚会出现"手填是 88.5、导入是 88"这种口径分裂。
 */
#ifndef GS_GRADE_STORE_H
#define GS_GRADE_STORE_H

#include "sqlite_api.h"

/* 四个分数槽位，顺序与 grade_sheet 的列顺序一致 */
#define GI_REG 0
#define GI_MID 1
#define GI_FIN 2
#define GI_MK  3

typedef struct {
    double v[4];
    int    has[4];
} grade_input;

/* 写一名学生的一次录入。调用方负责事务（BEGIN/COMMIT/ROLLBACK）。
 * kind 为补考记录类型："补考" 或 "重修"。
 * 返回 1 = 有写入，0 = 没有可写内容，-1 = 语句失败。 */
int grade_store_one(sqlite3 *db, long long enrollment_id, const grade_input *in,
                    const char *kind, long long uid, const char *ts,
                    double wr, double wf);

#endif /* GS_GRADE_STORE_H */
