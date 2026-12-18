/* timestamp.c */
#include "timestamp.h"

#include <stdio.h>
#include <time.h>

void now_local_str(char *out, size_t cap)
{
    time_t t = time(NULL);
    struct tm tmv;

    if (!out || cap == 0) return;
    if (localtime_s(&tmv, &t) != 0) {
        snprintf(out, cap, "1970-01-01 00:00:00");
        return;
    }
    strftime(out, cap, "%Y-%m-%d %H:%M:%S", &tmv);
}

void today_local_str(char *out, size_t cap)
{
    time_t t = time(NULL);
    struct tm tmv;

    if (!out || cap == 0) return;
    if (localtime_s(&tmv, &t) != 0) {
        snprintf(out, cap, "1970-01-01");
        return;
    }
    strftime(out, cap, "%Y-%m-%d", &tmv);
}

long long now_unix(void)
{
    return (long long)time(NULL);
}
