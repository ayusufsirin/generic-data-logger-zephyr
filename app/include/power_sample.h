#pragma once

#include <stdint.h>

struct power_sample {
    uint64_t time_ms;

    int32_t raw_current_mv;
    int32_t raw_voltage_mv;

    float voltage_v;
    float current_a;
    float power_w;

    float mah;
    float wh;
};
