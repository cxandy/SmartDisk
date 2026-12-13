#pragma once
#include <limits.h>
#include <stdint.h>

static inline uint32_t traffic_rate(uint64_t total, uint64_t previous, int64_t elapsed_us)
{
    if (total < previous || elapsed_us <= 0) return 0;
    uint64_t delta = total - previous;
    if (delta > UINT64_MAX / 1000000ULL) return UINT32_MAX;
    uint64_t value = (delta * 1000000ULL) / (uint64_t)elapsed_us;
    return value > UINT32_MAX ? UINT32_MAX : (uint32_t)value;
}
