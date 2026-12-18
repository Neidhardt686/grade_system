/* appctx.h - 应用上下文（贯穿请求处理的数据句柄与配置） */
#ifndef GS_APPCTX_H
#define GS_APPCTX_H

#include "cfg.h"
#include "sqlite_api.h"

typedef struct {
    sqlite3 *db;
    config_t cfg;
} app_ctx;

#endif /* GS_APPCTX_H */
