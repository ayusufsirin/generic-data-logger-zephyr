#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Pure policy functions shared by firmware and host tests. */
static inline bool gdl_sync_due(uint32_t pending, uint32_t limit,
                               int64_t elapsed_ms, uint32_t max_ms)
{
    return pending != 0U && (pending >= limit || elapsed_ms >= (int64_t)max_ms);
}
/* Strict root log names prevent FAT alias/path traversal and JSON injection. */
static inline bool gdl_log_name(const char *name)
{
    if (!name) return false;
    const char *p = name;
    const char *prefix = (*p == 'l') ? "log_" : "motion_";
    while (*prefix) if (*p++ != *prefix++) return false;
    unsigned digits = 0;
    while (*p >= '0' && *p <= '9') { ++p; ++digits; }
    return digits >= 4 && digits <= 10 && p[0] == '.' && p[1] == 'c' &&
           p[2] == 's' && p[3] == 'v' && p[4] == '\0';
}
