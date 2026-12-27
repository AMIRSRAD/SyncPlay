#pragma once

#include <algorithm>

// Token bucket: `burst` at once, then `perSecond` on average.
struct RateLimit {
    double tokens = -1.0;
    double lastMs = 0.0;

    bool allow(double nowMs, double perSecond, double burst) {
        if (tokens < 0.0)
            tokens = burst;
        else
            tokens = std::min(burst, tokens + (nowMs - lastMs) / 1000.0 * perSecond);
        lastMs = nowMs;
        if (tokens < 1.0)
            return false;
        tokens -= 1.0;
        return true;
    }
};
