#pragma once

#include "features.hpp"
#include <array>
#include <vector>
#include <cstdint>
#include <cassert>
#include <random>
#include <istream>
#include <ostream>
#include "adam.hpp"

namespace nnue {

constexpr int ACCUMULATOR_SIZE = 256;

using Accumulator = std::array<float, ACCUMULATOR_SIZE>;

class FeatureTransformer {
private:
    std::vector<float> weights;//to store the wieghts of a neuron
    std::vector<float> weightGrad;//to store each weights loss gradient i.e. dl/dw=dl/daccumulator(x=1);

    Accumulator bias{};//bias of each
    Accumulator biasGrad{};//bias grad of each

    //adam uses error to smooth out over all grads
    std::vector<float> mWeights, vWeights;
    Accumulator mBias{}, vBias{};
    int64_t adamStep = 0;

    std::vector<int> touchedFeatures;//feactures that were activated for this result
    std::vector<uint8_t> touched;//basically bool for us

public:
    explicit FeatureTransformer(unsigned seed = 12345)
        : weights(FEATURE_COUNT * ACCUMULATOR_SIZE, 0.0f),
          weightGrad(FEATURE_COUNT * ACCUMULATOR_SIZE, 0.0f),
          mWeights(FEATURE_COUNT * ACCUMULATOR_SIZE, 0.0f),
          vWeights(FEATURE_COUNT * ACCUMULATOR_SIZE, 0.0f),
          touched(FEATURE_COUNT, 0) {
        std::mt19937 rng(seed);
        std::normal_distribution<float> dist(0.0f, 0.05f);
        for (float& w : weights) w = dist(rng);
        bias.fill(0.5f);
    }

    void save(std::ostream& os) const {
        os.write(reinterpret_cast<const char*>(weights.data()), static_cast<std::streamsize>(weights.size() * sizeof(float)));
        os.write(reinterpret_cast<const char*>(bias.data()), static_cast<std::streamsize>(bias.size() * sizeof(float)));
    }
    void load(std::istream& is) {
        is.read(reinterpret_cast<char*>(weights.data()), static_cast<std::streamsize>(weights.size() * sizeof(float)));
        is.read(reinterpret_cast<char*>(bias.data()), static_cast<std::streamsize>(bias.size() * sizeof(float)));
    }

    Accumulator transform(const FeatureSet& features) const {
        Accumulator output = bias;

        for (int i = 0; i < features.count; i++) {
            int index = features.indices[i];

            assert(index >= 0 && index < FEATURE_COUNT);

            const float* row = &weights[index * ACCUMULATOR_SIZE];

            for (int j = 0; j < ACCUMULATOR_SIZE; j++)
                output[j] += row[j];
        }

        return output;
    }

    // upstreamGradient = dL/daccumulator
    void accumulateGradients(const FeatureSet& features,const Accumulator& upstreamGradient) {
        for (int j = 0; j < ACCUMULATOR_SIZE; j++)
            biasGrad[j] += upstreamGradient[j];

        for (int i = 0; i < features.count; i++) {
            int index = features.indices[i];

            assert(index >= 0 && index < FEATURE_COUNT);

            if (!touched[index]) {
                touched[index] = 1;
                touchedFeatures.push_back(index);
            }

            float* gradRow = &weightGrad[index * ACCUMULATOR_SIZE];

            for (int j = 0; j < ACCUMULATOR_SIZE; j++)
                gradRow[j] += upstreamGradient[j];
        }
    }

    // Adam update. Only rows of features seen in this batch are touched ("lazy" Adam):
    // 40960 x 256 weights would be far too slow to update every step, and an unseen
    // feature has zero gradient anyway. Typical learningRate: 1e-3.
    void applyGradients(float learningRate, int batchSize) {
        assert(batchSize > 0);

        const float inv = 1.0f / batchSize;
        const AdamStep adam(learningRate, ++adamStep);

        for (int index : touchedFeatures) {
            const size_t base = static_cast<size_t>(index) * ACCUMULATOR_SIZE;

            for (int j = 0; j < ACCUMULATOR_SIZE; j++) {
                adam.update(weights[base + j], mWeights[base + j], vWeights[base + j],
                            weightGrad[base + j] * inv);
                weightGrad[base + j] = 0.0f;
            }

            touched[index] = 0;
        }

        for (int j = 0; j < ACCUMULATOR_SIZE; j++) {
            adam.update(bias[j], mBias[j], vBias[j], biasGrad[j] * inv);
            biasGrad[j] = 0.0f;
        }

        touchedFeatures.clear();
    }
};

}