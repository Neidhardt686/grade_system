/* router.h */
#ifndef GS_ROUTER_H
#define GS_ROUTER_H

#include "appctx.h"
#include "http.h"

void router_init(const app_ctx *app);

/* 与 http_serve 的 dispatch 签名一致 */
void app_dispatch(http_request *req, http_response *res);

#endif /* GS_ROUTER_H */
