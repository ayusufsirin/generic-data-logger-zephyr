#pragma once
#include "power_sample.h"
#include "motion_sample.h"

enum measurement_kind { MEASUREMENT_POWER, MEASUREMENT_MOTION };
struct measurement_record {
    enum measurement_kind kind;
    union {
        struct power_sample power;
#if defined(CONFIG_GDL_MOTION_SOURCE)
        struct motion_sample motion;
#endif
    } data;
};
