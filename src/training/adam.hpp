#pragma once

#include <cmath>
#include <cstdint>

namespace nnue {

struct AdamConfig {
    float beta1 = 0.9f;    // memory of the average gradient
    float beta2 = 0.999f;  // memory of the average squared gradient (how bumpy)
    float eps   = 1e-8f;   // avoids division by zero
};

// perstep constants shared by every weight in one update.
struct AdamStep {
    float lr;
    float bias1;  // 1 - beta1^t
    float bias2;  // 1 - beta2^t
    AdamConfig cfg;

    AdamStep(float learningRate, int64_t t, const AdamConfig& c = AdamConfig{}):
        lr(learningRate),
        bias1(1.0f - std::pow(c.beta1, static_cast<float>(t))),
        bias2(1.0f - std::pow(c.beta2, static_cast<float>(t))),
        cfg(c) {}

    // w= weight m/v= its two averages (curr) g= till now averaged
    inline void update(float& w, float& m, float& v, float g) const {
        m = cfg.beta1 * m + (1.0f - cfg.beta1) * g;
        v = cfg.beta2 * v + (1.0f - cfg.beta2) * g * g;
        const float mHat = m / bias1;
        const float vHat = v / bias2;
        w -= lr * mHat / (std::sqrt(vHat) + cfg.eps);
    }
};

}  // namespace nnue
