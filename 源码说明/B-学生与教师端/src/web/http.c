/* http.c */
#include "http.h"
#include "xstr.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEADER_LIMIT (16 * 1024)
/* 成绩导入要传 xlsx，1MB 对几十人的表足够，但教师常把整学期的表
 * 一起传上来，放宽到 8MB。超限直接 413，不静默截断。 */
#define BODY_LIMIT   (8 * 1024 * 1024)
#define RECV_TIMEOUT_MS 15000

/* 请求体超额时要先把对端还在推的字节读掉，原因见 drain_request_body。 */
#define DRAIN_LIMIT  (32L * 1024L * 1024L)
#define DRAIN_MS     3000

static const char *reason_phrase(int status)
{
    switch (status) {
    case 200: return "OK";
    case 302: return "Found";
    case 303: return "See Other";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    default:  return "OK";
    }
}

const char *http_path_param(const http_request *req, const char *name)
{
    int i;
    for (i = 0; i < req->nparams; i++) {
        if (strcmp(req->pname[i], name) == 0) return req->pval[i];
    }
    return NULL;
}

/* ---------- multipart/form-data ----------
 * 只实现表单上传需要的部分：按 boundary 切分部件、读
 * Content-Disposition 的 name/filename、把部件内容当原始字节看待。
 * 不解析嵌套 multipart、不解析非 ASCII 的 filename（用不到）。
 */

typedef struct {
    char        name[64];
    char        filename[160];
    const char *data;
    size_t      len;
} mp_part;

typedef int (*mp_cb)(void *ud, const mp_part *part);

static const char *find_bytes(const char *hay, size_t hlen, const char *needle, size_t nlen)
{
    size_t i;

    if (!hay || nlen == 0 || hlen < nlen) return NULL;
    for (i = 0; i + nlen <= hlen; i++) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0) return hay + i;
    }
    return NULL;
}

static int mp_boundary(const http_request *req, char *out, size_t cap)
{
    const char *p;
    size_t k = 0;

    if (!strstr(req->ctype, "multipart/form-data")) return 0;
    p = strstr(req->ctype, "boundary=");
    if (!p) return 0;
    p += 9;
    if (*p == '"' || *p == '\'') p++;
    while (*p && *p != '"' && *p != '\'' && *p != ';' && *p != ' ' && k + 1 < cap) {
        out[k++] = *p++;
    }
    out[k] = '\0';
    return k > 0;
}

/* 从 Content-Disposition 头里取 name="..." / filename="..." */
static void mp_take(const char *hdr, const char *hdr_end, const char *key,
                    char *out, size_t cap)
{
    const char *p = find_bytes(hdr, (size_t)(hdr_end - hdr), key, strlen(key));

    if (cap) out[0] = '\0';
    if (!p) return;
    p += strlen(key);
    {
        size_t k = 0;
        while (p < hdr_end && *p != '"' && k + 1 < cap) out[k++] = *p++;
        if (cap) out[k] = '\0';
    }
}

static void mp_walk(const http_request *req, mp_cb cb, void *ud)
{
    char bnd[128];
    char dash[136];
    char sep[140];
    size_t dashlen, seplen;
    const char *body = req->body;
    size_t blen = req->body_len;
    const char *p;

    if (!body || blen == 0) return;
    if (!mp_boundary(req, bnd, sizeof(bnd))) return;

    dashlen = (size_t)snprintf(dash, sizeof(dash), "--%s", bnd);
    seplen = (size_t)snprintf(sep, sizeof(sep), "\r\n--%s", bnd);

    p = find_bytes(body, blen, dash, dashlen);
    while (p) {
        const char *q = p + dashlen;
        const char *remain_end = body + blen;
        const char *hdr_end, *data, *next;
        mp_part part;

        if (q + 2 > remain_end) break;
        if (q[0] == '-' && q[1] == '-') break;      /* 结束分隔符 */
        if (q[0] == '\r' && q[1] == '\n') q += 2;

        hdr_end = find_bytes(q, (size_t)(remain_end - q), "\r\n\r\n", 4);
        if (!hdr_end) break;
        data = hdr_end + 4;

        next = find_bytes(data, (size_t)(remain_end - data), sep, seplen);
        if (!next) next = remain_end;

        memset(&part, 0, sizeof(part));
        part.data = data;
        part.len = (size_t)(next - data);

        {
            const char *cd = find_bytes(q, (size_t)(hdr_end - q), "Content-Disposition:", 20);
            if (cd) {
                const char *eol = find_bytes(cd, (size_t)(hdr_end - cd), "\r\n", 2);
                const char *lim = eol ? eol : hdr_end;
                mp_take(cd, lim, "name=\"", part.name, sizeof(part.name));
                mp_take(cd, lim, "filename=\"", part.filename, sizeof(part.filename));
            }
        }

        if (cb(ud, &part)) return;
        p = (next < remain_end) ? next + 2 : NULL;
    }
}

typedef struct {
    const char *key;
    char       *out;
    size_t      cap;
    int         found;
} mp_field_ctx;

static int mp_cb_field(void *ud, const mp_part *part)
{
    mp_field_ctx *c = (mp_field_ctx *)ud;
    size_t n;

    if (part->filename[0]) return 0;              /* 文件部件不当普通字段 */
    if (strcmp(part->name, c->key) != 0) return 0;

    n = part->len;
    if (n >= c->cap) n = c->cap - 1;
    memcpy(c->out, part->data, n);
    c->out[n] = '\0';
    c->found = 1;
    return 1;
}

static int http_multipart_field(const http_request *req, const char *key,
                                char *out, size_t cap)
{
    mp_field_ctx c;

    c.key = key;
    c.out = out;
    c.cap = cap;
    c.found = 0;
    mp_walk(req, mp_cb_field, &c);
    return c.found;
}

typedef struct {
    const char *field;
    http_upload *out;
    int          found;
} mp_file_ctx;

static int mp_cb_file(void *ud, const mp_part *part)
{
    mp_file_ctx *c = (mp_file_ctx *)ud;

    if (!part->filename[0]) return 0;
    if (strcmp(part->name, c->field) != 0) return 0;

    snprintf(c->out->filename, sizeof(c->out->filename), "%s", part->filename);
    c->out->data = part->data;
    c->out->len = part->len;
    c->found = 1;
    return 1;
}

int http_multipart_file(const http_request *req, const char *field, http_upload *out)
{
    mp_file_ctx c;

    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    c.field = field;
    c.out = out;
    c.found = 0;
    mp_walk(req, mp_cb_file, &c);
    return c.found;
}

int http_form_field(const http_request *req, const char *key, char *out, size_t cap)
{
    if (!out || cap == 0) return 0;
    out[0] = '\0';

    /* 文件上传表单里 csrf 是普通部件，得走 multipart 解析才找得到 */
    if (req->ctype[0] && strstr(req->ctype, "multipart/form-data")) {
        if (http_multipart_field(req, key, out, cap)) return 1;
    }

    if (req->body && req->body_len > 0) {
        if (form_get(req->body, key, out, cap)) return 1;
    }
    if (req->query[0]) {
        if (form_get(req->query, key, out, cap)) return 1;
    }
    return 0;
}

void http_res_init(http_response *res)
{
    res->status = 200;
    sb_init(&res->body);
    sb_init(&res->extra_headers);
    snprintf(res->content_type, sizeof(res->content_type), "text/html; charset=utf-8");
    res->location[0] = '\0';
    res->set_cookie[0] = '\0';
}

void http_res_free(http_response *res)
{
    sb_free(&res->body);
    sb_free(&res->extra_headers);
}

void http_res_text(http_response *res, int status, const char *text)
{
    res->status = status;
    snprintf(res->content_type, sizeof(res->content_type), "text/plain; charset=utf-8");
    sb_clear(&res->body);
    sb_add(&res->body, text ? text : "");
}

void http_res_html(http_response *res, int status, const char *html, size_t len)
{
    res->status = status;
    snprintf(res->content_type, sizeof(res->content_type), "text/html; charset=utf-8");
    sb_clear(&res->body);
    sb_addn(&res->body, html, len);
}

void http_res_redirect(http_response *res, const char *location)
{
    res->status = 302;
    snprintf(res->location, sizeof(res->location), "%s", location ? location : "/");
    sb_clear(&res->body);
    sb_add(&res->body, "<!doctype html><meta charset=\"utf-8\"><title>跳转中</title>");
}

void http_res_header(http_response *res, const char *line)
{
    sb_add(&res->extra_headers, line);
    sb_add(&res->extra_headers, "\r\n");
}

void http_res_cookie(http_response *res, const char *cookie)
{
    snprintf(res->set_cookie, sizeof(res->set_cookie), "%s", cookie ? cookie : "");
}

/* ------------------------------------------------------------------ */

static int read_headers(SOCKET s, char *buf, size_t cap, size_t *out_len)
{
    size_t total = 0;

    while (total + 1 < cap) {
        int n = recv(s, buf + total, (int)(cap - total - 1), 0);
        if (n <= 0) return -1;
        total += (size_t)n;
        buf[total] = '\0';
        if (strstr(buf, "\r\n\r\n")) {
            *out_len = total;
            return 0;
        }
    }
    return -1;
}

static const char *find_header(const char *headers, const char *name)
{
    const char *p = headers;
    size_t nlen = strlen(name);

    while (p && *p) {
        const char *eol = strstr(p, "\r\n");
        if (!eol) break;
        if (_strnicmp(p, name, nlen) == 0 && p[nlen] == ':') {
            const char *v = p + nlen + 1;
            while (*v == ' ' || *v == '\t') v++;
            return v;
        }
        p = eol + 2;
    }
    return NULL;
}

static void parse_cookie(const char *cookie_hdr, char *sid, size_t cap)
{
    const char *p;

    sid[0] = '\0';
    if (!cookie_hdr) return;

    p = strstr(cookie_hdr, "sid=");
    if (!p) return;
    p += 4;
    while (*p && *p != ';' && *p != '\r' && *p != '\n') {
        if (cap > 1) {
            *sid++ = *p;
            cap--;
        }
        p++;
    }
    *sid = '\0';
}

/* 只读解析请求行。
 * 关键：绝不能就地把空格改成 '\0'——那会让 headers 缓冲区在请求行末尾
 * 提前截断，后续 find_header 用 strstr 找 "\r\n" 会直接失败，
 * 结果是所有请求头都读不到（Content-Length 变 0，表单永远为空）。 */
static int parse_request_line(const char *line, http_request *req)
{
    const char *sp1, *sp2, *q;
    char target[512];
    size_t mlen, tlen;

    sp1 = strchr(line, ' ');
    if (!sp1) return -1;
    sp2 = strchr(sp1 + 1, ' ');
    if (!sp2) return -1;

    mlen = (size_t)(sp1 - line);
    if (mlen == 0 || mlen >= sizeof(req->method)) return -1;
    memcpy(req->method, line, mlen);
    req->method[mlen] = '\0';

    tlen = (size_t)(sp2 - (sp1 + 1));
    if (tlen == 0 || tlen >= sizeof(target)) return -1;
    memcpy(target, sp1 + 1, tlen);
    target[tlen] = '\0';

    q = strchr(target, '?');
    if (q) {
        size_t plen = (size_t)(q - target);
        if (plen >= sizeof(req->path)) return -1;
        memcpy(req->path, target, plen);
        req->path[plen] = '\0';
        snprintf(req->query, sizeof(req->query), "%s", q + 1);
    } else {
        snprintf(req->path, sizeof(req->path), "%s", target);
    }
    return 0;
}

/* send 可能只发送部分数据（大页面时确实会发生），必须循环直到发完 */
static void send_all(SOCKET s, const char *buf, size_t len)
{
    size_t off = 0;
    while (off < len) {
        int n = send(s, buf + off, (int)(len - off), 0);
        if (n <= 0) return;
        off += (size_t)n;
    }
}

static void send_response(SOCKET s, http_response *res)
{
    char head[2048];
    int n;
    /* 默认所有响应不可缓存（页面里可能带一次性提示、CSRF 令牌）。
     * 静态资源由 handler 显式给出 Cache-Control，此时不能再发默认值，
     * 否则同一个响应里会出现两条互相矛盾的缓存头。 */
    const char *cache = strstr(sb_str(&res->extra_headers), "Cache-Control") != NULL
                        ? "" : "Cache-Control: no-store\r\n";

    n = snprintf(head, sizeof(head),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %llu\r\n"
        "%s"
        "X-Content-Type-Options: nosniff\r\n"
        "X-Frame-Options: DENY\r\n"
        "Referrer-Policy: no-referrer\r\n"
        "Connection: close\r\n",
        res->status, reason_phrase(res->status),
        res->content_type,
        (unsigned long long)res->body.len,
        cache);

    send_all(s, head, (size_t)n);

    if (res->location[0]) {
        char loc[600];
        snprintf(loc, sizeof(loc), "Location: %s\r\n", res->location);
        send_all(s, loc, strlen(loc));
    }
    if (res->set_cookie[0]) {
        char ck[600];
        snprintf(ck, sizeof(ck), "Set-Cookie: %s\r\n", res->set_cookie);
        send_all(s, ck, strlen(ck));
    }
    if (res->extra_headers.len > 0) {
        send_all(s, sb_str(&res->extra_headers), res->extra_headers.len);
    }
    send_all(s, "\r\n", 2);

    if (res->body.len > 0) {
        send_all(s, sb_str(&res->body), res->body.len);
    }
}

/* 请求体超额时，对端往往还在往里推数据。此时直接 closesocket 会让
 * Windows 发出 RST，浏览器看到的是「连接被重置」，我们刚写的 413 页面
 * 根本到不了它手里（实测 9MB 上传就是这样失败的）。所以先把还在路上
 * 的字节读掉再回 413：最多读 32MB、最多花 3 秒，避免被恶意大包拖住。 */
static void drain_request_body(SOCKET client, long content_len)
{
    char sink[8192];
    long left = content_len;
    DWORD t0 = GetTickCount();

    if (left <= 0) return;
    if (left > DRAIN_LIMIT) left = DRAIN_LIMIT;
    while (left > 0) {
        int want = left > (long)sizeof(sink) ? (int)sizeof(sink) : (int)left;
        int n = recv(client, sink, want, 0);
        if (n <= 0) return;
        left -= n;
        if ((DWORD)(GetTickCount() - t0) > DRAIN_MS) return;
    }
}

static void handle_connection(SOCKET client, const char *ip,
                              void (*dispatch)(http_request *, http_response *))
{
    char *headers = NULL;
    size_t hlen = 0;
    http_request req;
    http_response res;
    const char *cl_hdr;
    long content_len = 0;
    char *end;

    memset(&req, 0, sizeof(req));
    headers = (char *)malloc(HEADER_LIMIT);
    if (!headers) return;

    if (read_headers(client, headers, HEADER_LIMIT, &hlen) != 0) {
        free(headers);
        return;
    }

    if (parse_request_line(headers, &req) != 0) {
        http_res_init(&res);
        http_res_text(&res, 400, "400 Bad Request");
        send_response(client, &res);
        http_res_free(&res);
        free(headers);
        return;
    }

    snprintf(req.ip, sizeof(req.ip), "%s", ip);

    cl_hdr = find_header(headers, "Content-Length");
    if (cl_hdr) {
        content_len = strtol(cl_hdr, &end, 10);
        if (content_len < 0 || content_len > BODY_LIMIT) {
            drain_request_body(client, content_len);
            http_res_init(&res);
            http_res_text(&res, 413,
                "413 上传内容过大\n\n"
                "单个请求上限 8MB。如果成绩表很大，请在 Excel 里删掉不需要的列/工作表，"
                "或拆分成多个文件分批导入。");
            send_response(client, &res);
            http_res_free(&res);
            free(headers);
            return;
        }
    }

    {
        const char *ct = find_header(headers, "Content-Type");
        if (ct) {
            size_t i = 0;
            while (ct[i] && ct[i] != '\r' && ct[i] != '\n' && i < sizeof(req.ctype) - 1) {
                req.ctype[i] = ct[i];
                i++;
            }
            req.ctype[i] = '\0';
        }
    }

    if (content_len > 0) {
        const char *hdr_end = strstr(headers, "\r\n\r\n");
        size_t already;
        size_t body_got = 0;

        req.body = (char *)malloc((size_t)content_len + 1);
        if (!req.body) {
            http_res_init(&res);
            http_res_text(&res, 500, "500");
            send_response(client, &res);
            http_res_free(&res);
            free(headers);
            return;
        }

        /* 头解析时可能已把部分 body 一起读进来了 */
        already = hdr_end ? hlen - (size_t)((hdr_end + 4) - headers) : 0;
        if (already > (size_t)content_len) already = (size_t)content_len;
        if (already > 0 && hdr_end) {
            memcpy(req.body, hdr_end + 4, already);
            body_got = already;
        }
        while (body_got < (size_t)content_len) {
            int n = recv(client, req.body + body_got,
                         (int)((size_t)content_len - body_got), 0);
            if (n <= 0) break;
            body_got += (size_t)n;
        }
        req.body[body_got] = '\0';
        req.body_len = body_got;
    }

    {
        const char *ck = find_header(headers, "Cookie");
        parse_cookie(ck, req.sid, sizeof(req.sid));
    }
    {
        const char *ua = find_header(headers, "User-Agent");
        if (ua) {
            size_t i = 0;
            while (ua[i] && ua[i] != '\r' && ua[i] != '\n' && i < sizeof(req.user_agent) - 1) {
                req.user_agent[i] = ua[i];
                i++;
            }
            req.user_agent[i] = '\0';
        }
    }

#ifdef GS_DEBUG_HTTP
    fprintf(stderr, "[dbg] method=%s path=%s cl=%ld body_len=%zu body=[%.40s]\n",
            req.method, req.path, content_len, req.body_len,
            req.body ? req.body : "(null)");
#endif
    http_res_init(&res);
    dispatch(&req, &res);
    send_response(client, &res);
    http_res_free(&res);

    free(req.body);
    free(headers);
}

int http_serve(const char *addr, int port,
               void (*dispatch)(http_request *, http_response *))
{
    WSADATA wsa;
    SOCKET ls;
    struct sockaddr_in sa;
    DWORD timeout = RECV_TIMEOUT_MS;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "[http] WSAStartup 失败\n");
        return -1;
    }

    ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) {
        fprintf(stderr, "[http] 创建套接字失败\n");
        WSACleanup();
        return -1;
    }

    /* Windows 上绝不能用 SO_REUSEADDR：它允许两个进程同时绑定同一端口，
     * 后启动的那个"看起来启动成功"，但连接会落到另一个进程手里——
     * 表现为页面内容完全不属于本程序，极难排查（本机就出现了这种静默抢占）。
     * SO_EXCLUSIVEADDRUSE 让第二个绑定直接失败，启动时就能看到明确提示。 */
    {
        int on = 1;
#ifdef SO_EXCLUSIVEADDRUSE
        setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&on, sizeof(on));
#else
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
#endif
    }

    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((u_short)port);
    if (inet_pton(AF_INET, addr, &sa.sin_addr) != 1) {
        sa.sin_addr.s_addr = inet_addr("127.0.0.1");
    }

    if (bind(ls, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        int err = WSAGetLastError();
        fprintf(stderr, "\n[http] 端口 %d 绑定失败（WSA 错误 %d）\n", port, err);
        if (err == 10048) {
            fprintf(stderr,
                "[http] 该端口已被别的程序占用——最常见的是另一个成绩管理系统实例，\n"
                "[http] 或本程序已经在运行。请先关掉它，或把 config.ini 里的 port\n"
                "[http] 改成一个空闲端口（如 8081）后重新启动。\n");
        }
        closesocket(ls);
        WSACleanup();
        return -1;
    }

    if (listen(ls, 16) != 0) {
        fprintf(stderr, "[http] listen 失败\n");
        closesocket(ls);
        WSACleanup();
        return -1;
    }

    printf("[http] 已监听 http://%s:%d/\n", addr, port);
    fflush(stdout);

    for (;;) {
        struct sockaddr_in peer;
        int plen = sizeof(peer);
        SOCKET client;
        char ip[48];

        client = accept(ls, (struct sockaddr *)&peer, &plen);
        if (client == INVALID_SOCKET) continue;

        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof(timeout));

        snprintf(ip, sizeof(ip), "%u.%u.%u.%u",
                 (unsigned)(peer.sin_addr.s_addr & 0xff),
                 (unsigned)((peer.sin_addr.s_addr >> 8) & 0xff),
                 (unsigned)((peer.sin_addr.s_addr >> 16) & 0xff),
                 (unsigned)((peer.sin_addr.s_addr >> 24) & 0xff));

        handle_connection(client, ip, dispatch);
        closesocket(client);
    }
}
