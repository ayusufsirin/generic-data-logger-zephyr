#pragma once

#include <stdint.h>
#include "power_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

struct energy_meter_state {
    uint64_t last_time_ms;
    float mah;
    float wh;
};

void energy_meter_init(struct energy_meter_state *state);
void energy_meter_update(struct energy_meter_state *state, struct power_sample *sample);

#ifdef __cplusplus
}
#endif
