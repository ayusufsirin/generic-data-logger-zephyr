#include "energy_meter.h"

void energy_meter_init(struct energy_meter_state *state)
{
    state->last_time_ms = 0;
    state->mah = 0.0f;
    state->wh = 0.0f;
}

void energy_meter_update(struct energy_meter_state *state, struct power_sample *sample)
{
    if (state->last_time_ms == 0) {
        state->last_time_ms = sample->time_ms;
        sample->mah = state->mah;
        sample->wh = state->wh;
        return;
    }

    const uint64_t dt_ms = sample->time_ms - state->last_time_ms;
    const float dt_h = (float)dt_ms / 3600000.0f;

    state->mah += sample->current_a * dt_h * 1000.0f;
    state->wh += sample->power_w * dt_h;
    state->last_time_ms = sample->time_ms;

    sample->mah = state->mah;
    sample->wh = state->wh;
}
