#pragma once

#include <math.h>
#include <stdint.h>

// Helpers for snapping scaled logical values to whole physical pixels. They carry no scaling policy;
// the reference-fit policy is in ui/reference_fit.h.

static inline float ui_snap_to_pixel(float value) {
    return (float)(int)(value + 0.5f);
}

static inline float ui_scale_and_snap(float value, float scale) {
    return ui_snap_to_pixel(value * scale);
}

static inline uint16_t ui_scale_and_snap_u16(float value, float scale) {
    float scaled = value * scale + 0.5f;
    if (!(scaled > 0.0f)) {
        return 0;
    }
    if (scaled >= (float)UINT16_MAX) {
        return UINT16_MAX;
    }
    return (uint16_t)scaled;
}

static inline float ui_scale_or_one(float scale) {
    return (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
}
