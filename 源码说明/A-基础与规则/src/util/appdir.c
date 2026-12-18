/* appdir.c */
#include "appdir.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>

static char    g_dir[APPDIR_MAX]  = {0};
static wchar_t g_wdir[APPDIR_MAX] = {0};

int utf8_to_wide(const char *src, wchar_t *dst, size_t cap)
{
    int n;
    if (!src || !dst || cap == 0) return -1;
    n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, (int)cap);
    if (n <= 0) { dst[0] = L'\0'; return -1; }
    return n - 1;
}

int wide_to_utf8(const wchar_t *src, char *dst, size_t cap)
{
    int n;
    if (!src || !dst || cap == 0) return -1;
    n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, (int)cap, NULL, NULL);
    if (n <= 0) { dst[0] = '\0'; return -1; }
    return n - 1;
}

const char *app_dir(void)
{
    wchar_t wexe[MAX_PATH];
    DWORD n;
    wchar_t *slash;

    if (g_dir[0]) return g_dir;

    n = GetModuleFileNameW(NULL, wexe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        snprintf(g_dir, sizeof(g_dir), ".\\");
        wcscpy(g_wdir, L".\\");
        return g_dir;
    }

    slash = wcsrchr(wexe, L'\\');
    if (slash) *(slash + 1) = L'\0';
    else wcscpy(wexe, L".\\");

    if (wide_to_utf8(wexe, g_dir, sizeof(g_dir)) < 0) {
        snprintf(g_dir, sizeof(g_dir), ".\\");
        wcscpy(g_wdir, L".\\");
        return g_dir;
    }
    wcsncpy(g_wdir, wexe, APPDIR_MAX - 1);
    g_wdir[APPDIR_MAX - 1] = L'\0';
    return g_dir;
}

int app_path(const char *rel, char *out, size_t cap)
{
    int n;

    if (!rel || !out || cap == 0) return -1;
    app_dir();

    if (rel[0] == '\\' || rel[0] == '/' || (rel[0] && rel[1] == ':')) {
        n = snprintf(out, cap, "%s", rel);
    } else {
        n = snprintf(out, cap, "%s%s", g_dir, rel);
    }
    if (n < 0 || (size_t)n >= cap) return -1;
    return 0;
}

int app_wpath(const char *rel, wchar_t *out, size_t cap)
{
    wchar_t wrel[APPDIR_MAX];

    if (!rel || !out || cap == 0) return -1;
    app_dir();

    if (utf8_to_wide(rel, wrel, APPDIR_MAX) < 0) return -1;

    if (wrel[0] == L'\\' || wrel[0] == L'/' || (wrel[0] && wrel[1] == L':')) {
        if (wcslen(wrel) + 1 > cap) return -1;
        wcscpy(out, wrel);
    } else {
        if (wcslen(g_wdir) + wcslen(wrel) + 1 > cap) return -1;
        wcscpy(out, g_wdir);
        wcscat(out, wrel);
    }
    return 0;
}

int app_mkdir(const char *path_utf8)
{
    wchar_t wpath[APPDIR_MAX];

    if (!path_utf8 || !*path_utf8) return -1;
    if (app_wpath(path_utf8, wpath, APPDIR_MAX) != 0) return -1;
    if (CreateDirectoryW(wpath, NULL)) return 0;
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    return -1;
}
