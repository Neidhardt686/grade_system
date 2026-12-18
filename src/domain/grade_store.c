/* grade_store.c - 成绩 upsert 的唯一实现 */
#include "grade_store.h"
#include "gpa.h"

#include <math.h>
#include <string.h>

/* 正考记录：存在则更新，不存在且至少给了平时或期末才新建。
 * 若本次只填了补考（平时/期中/期末都没给），不去动正考记录——
 * 否则一次补考录入会把原来的平时、期末成绩清成 NULL。 */
static int store_normal(sqlite3 *db, long long eid, const grade_input *in,
                        long long uid, const char *ts, double wr, double wf)
{
    sqlite3_stmt *s = NULL;
    int exists = 0;
    double total = NAN;
    int has_normal = in->has[GI_REG] || in->has[GI_MID] || in->has[GI_FIN];

    if (!has_normal) return 0;

    if (sq_prepare(db, "SELECT id FROM grades WHERE enrollment_id=? AND attempt='正常'", &s) == 0) {
        sq_bind_int(s, 1, eid);
        exists = (sq_step(s) == SQ_ROW);
        sq_finalize(s);
    }

    if (in->has[GI_REG] && in->has[GI_FIN]) {
        total = gpa_total(in->v[GI_REG], in->v[GI_FIN], wr, wf);
    }

    if (exists) {
        if (sq_prepare(db, "UPDATE grades SET regular_score=?,midterm_score=?,final_score=?,"
                           "total_score=?,updated_at=? WHERE enrollment_id=? AND attempt='正常'",
                       &s) != 0) {
            return -1;
        }
        if (in->has[GI_REG]) sq_bind_double(s, 1, in->v[GI_REG]); else sq_bind_null(s, 1);
        if (in->has[GI_MID]) sq_bind_double(s, 2, in->v[GI_MID]); else sq_bind_null(s, 2);
        if (in->has[GI_FIN]) sq_bind_double(s, 3, in->v[GI_FIN]); else sq_bind_null(s, 3);
        if (total == total) sq_bind_double(s, 4, total); else sq_bind_null(s, 4);
        sq_bind_text(s, 5, ts);
        sq_bind_int(s, 6, eid);
        sq_step(s);
        sq_finalize(s);
        return 1;
    }

    if (sq_prepare(db, "INSERT INTO grades(enrollment_id,attempt,regular_score,midterm_score,"
                       "final_score,total_score,entered_by,created_at) "
                       "VALUES(?,'正常',?,?,?,?,?,?)", &s) != 0) {
        return -1;
    }
    sq_bind_int(s, 1, eid);
    if (in->has[GI_REG]) sq_bind_double(s, 2, in->v[GI_REG]); else sq_bind_null(s, 2);
    if (in->has[GI_MID]) sq_bind_double(s, 3, in->v[GI_MID]); else sq_bind_null(s, 3);
    if (in->has[GI_FIN]) sq_bind_double(s, 4, in->v[GI_FIN]); else sq_bind_null(s, 4);
    if (total == total) sq_bind_double(s, 5, total); else sq_bind_null(s, 5);
    sq_bind_int(s, 6, uid);
    sq_bind_text(s, 7, ts);
    sq_step(s);
    sq_finalize(s);
    return 1;
}

static int store_makeup(sqlite3 *db, long long eid, const grade_input *in,
                        const char *kind, long long uid, const char *ts)
{
    sqlite3_stmt *s = NULL;
    int exists = 0;

    if (!in->has[GI_MK]) return 0;

    if (sq_prepare(db, "SELECT id FROM grades WHERE enrollment_id=? AND attempt IN ('补考','重修')",
                   &s) == 0) {
        sq_bind_int(s, 1, eid);
        exists = (sq_step(s) == SQ_ROW);
        sq_finalize(s);
    }

    if (exists) {
        if (sq_prepare(db, "UPDATE grades SET attempt=?,total_score=?,updated_at=? "
                           "WHERE enrollment_id=? AND attempt IN ('补考','重修')", &s) != 0) {
            return -1;
        }
        sq_bind_text(s, 1, kind);
        sq_bind_double(s, 2, in->v[GI_MK]);
        sq_bind_text(s, 3, ts);
        sq_bind_int(s, 4, eid);
        sq_step(s);
        sq_finalize(s);
        return 1;
    }

    if (sq_prepare(db, "INSERT INTO grades(enrollment_id,attempt,total_score,entered_by,created_at) "
                       "VALUES(?,?,?,?,?)", &s) != 0) {
        return -1;
    }
    sq_bind_int(s, 1, eid);
    sq_bind_text(s, 2, kind);
    sq_bind_double(s, 3, in->v[GI_MK]);
    sq_bind_int(s, 4, uid);
    sq_bind_text(s, 5, ts);
    sq_step(s);
    sq_finalize(s);
    return 1;
}

int grade_store_one(sqlite3 *db, long long eid, const grade_input *in,
                    const char *kind, long long uid, const char *ts,
                    double wr, double wf)
{
    int a, b;

    if (!in) return 0;
    a = store_normal(db, eid, in, uid, ts, wr, wf);
    if (a < 0) return -1;
    b = store_makeup(db, eid, in, kind && kind[0] ? kind : "补考", uid, ts);
    if (b < 0) return -1;
    return (a || b) ? 1 : 0;
}
