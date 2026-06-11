#pragma once

#include "power_sample.h"
#include "sensor_current.h"
#include "sensor_voltage.h"
#include "energy_meter.h"

#ifdef __cplusplus
extern "C" {
#endif

struct sampler_context {
    struct current_sensor_config current_cfg;
    struct voltage_divider_config voltage_cfg;
    struct energy_meter_state energy;
};

int sampler_init(struct sampler_context *ctx);
int sampler_calibrate_current_zero(struct sampler_context *ctx);
int sampler_sample_once(struct sampler_context *ctx, struct power_sample *sample);
void power_logger_request_calibration(void);

#ifdef __cplusplus
}
#endif
