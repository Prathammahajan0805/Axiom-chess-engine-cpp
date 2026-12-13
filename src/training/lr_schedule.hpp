#pragma once

#include <cmath>

namespace nnue {
    
struct StepDecay {
    float base = 1e-3f;
    float gamma = 0.3f;
    int stepEpochs = 5;
    float minLr = 1e-6f;   // never go below this

    float at(int epoch) const {   // epoch counts from 0
        if (stepEpochs <= 0) return base < minLr ? minLr : base;   // 0 = no decay (and no divide by zero)
        const float lr = base * std::pow(gamma, static_cast<float>(epoch / stepEpochs));
        return lr < minLr ? minLr : lr;
    }
};

}  // namespace nnue