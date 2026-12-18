/* http.h - 极简 HTTP/1.1 服务（仅本机回环）
 *
 * 只实现系统需要的部分：GET/POST、表单编码、Cookie、Content-Length。
 * 不支持分块传输、不支持 keep-alive（每个请求一个连接，简单且安全）。
 */
#ifndef GS_HTTP_H
#define GS_HTTP_H

#include "strbuf.h"

#include <stddef.h>

#define HTTP_MAX_PARAMS 4

typedef struct {
    char   method[8];
    char   path[512];
    char   query[1024];
    char  *body;
    size_t body_len;

    char   sid[96];          /* 会话令牌 */
    char   ip[48];
    char   user_agent[128];
    char   ctype[160];       /* Content-Type，multipart 解析要用 */

    int    nparams;
    char   pname[HTTP_MAX_PARAMS][32];
    char   pval[HTTP_MAX_PARAMS][192];
} http_request;

/* 上传的文件部件。data 指向 req->body 内部，生命周期到 handler 返回为止，
 * 不要保存指针、不要 free。 */
typedef struct {
    char        filename[160];
    const char *data;
    size_t      len;
} http_upload;

typedef struct {
    int         status;
    strbuf      body;
    strbuf      extra_headers;
    char        content_type[80];
    char        location[512];
    char        set_cookie[512];
} http_response;

typedef struct {
    int   status;
    const char *reason;
} http_status_def;

const char *http_path_param(const http_request *req, const char *name);

/* 从 query 或 body 中取表单字段（先 body 后 query）。找到返回 1。 */
int http_form_field(const http_request *req, const char *key, char *out, size_t cap);

/* 取 multipart/form-data 里的文件部件。找到返回 1。
 * 只在 Content-Type 含 multipart/form-data 时有意义。 */
int http_multipart_file(const http_request *req, const char *field, http_upload *out);

void http_res_init(http_response *res);
void http_res_free(http_response *res);
void http_res_text(http_response *res, int status, const char *text);
void http_res_html(http_response *res, int status, const char *html, size_t len);
void http_res_redirect(http_response *res, const char *location);
void http_res_header(http_response *res, const char *line);
void http_res_cookie(http_response *res, const char *cookie);

/* 启动监听并进入阻塞循环。addr 为 "127.0.0.1"。永不返回，除非出错。 */
int http_serve(const char *addr, int port,
               void (*dispatch)(http_request *, http_response *));

#endif /* GS_HTTP_H */
