#include "format_utils.h"

#include <stdio.h>
#include <zephyr/sys/printk.h>

int format_float_3(char *buf, size_t len, float value)
{
    int negative = 0;
    if (value < 0.0f) {
        negative = 1;
        value = -value;
    }

    int32_t milli = (int32_t)(value * 1000.0f + 0.5f);
    int32_t whole = milli / 1000;
    int32_t frac = milli % 1000;

    if (negative) {
        return snprintk(buf, len, "-%ld.%03ld", (long)whole, (long)frac);
    }

    return snprintk(buf, len, "%ld.%03ld", (long)whole, (long)frac);
}
