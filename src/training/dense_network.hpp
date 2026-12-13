#pragma once

#include <array>
#include <vector>
#include <cmath>
#include <random>
#include <cassert>
#include<algorithm>
#include <istream>
#include <ostream>
#include "adam.hpp"

namespace nnue {

constexpr int DENSE_INPUT = 512;
constexpr int HIDDEN_SIZE = 128;

constexpr float HIDDEN_CLIP = 16.0f;
constexpr float HIDDEN_SCALE = 255.0f / HIDDEN_CLIP;
using DenseInput = std::array<float, DENSE_INPUT>;

struct DenseCache {
    DenseInput input{};
    std::array<float, HIDDEN_SIZE> hiddenZ{};
    std::array<float, HIDDEN_SIZE> hiddenA{};
};

struct ActivationStats {
    std::vector<float> values;

    double sum = 0.0;
    double sumSq = 0.0;
    uint64_t count = 0;

    float minimum = INFINITY;
    float maximum = -INFINITY;

    void add(float x) {
        values.push_back(x);

        sum += x;
        sumSq += static_cast<double>(x) * x;
        count++;

        minimum = std::min(minimum, x);
        maximum = std::max(maximum, x);
    }

    float percentile(float p) {
        assert(!values.empty());

        std::sort(values.begin(), values.end());

        size_t index = static_cast<size_t>(
            p * (values.size() - 1)
        );

        return values[index];
    }

    double mean() const {
        return sum / count;
    }

    double stddev() const {
        double m = mean();
        return std::sqrt(sumSq / count - m * m);
    }
};

class DenseNetwork {
private:
    // layer 1 the input layer 128 x 512
    std::vector<float> W1;
    std::array<float, HIDDEN_SIZE> b1{};
    
    // hidden layer 1 x 128
    std::array<float, HIDDEN_SIZE> W2{};
    float b2 = 0.0f;
    
    // gradient storage
    std::vector<float> gradW1;
    std::array<float, HIDDEN_SIZE> gradB1{};
    
    std::array<float, HIDDEN_SIZE> gradW2{};
    float gradB2 = 0.0f;
    
    // adam state m = running average of gradient v = running average of gradient^2
    std::vector<float> mW1, vW1;
    std::array<float, HIDDEN_SIZE> mB1{}, vB1{}, mW2{}, vW2{};
    float mB2 = 0.0f, vB2 = 0.0f;
    int64_t adamStep = 0;
    
    static float relu(float x) {
        return x > 0.0f ? x : 0.0f;
    }
    
    static float reluDerivative(float x) {
        return x > 0.0f ? 1.0f : 0.0f;
    }
    static float hiddenDerivative(float x) {
        return (x > 0.0f && x < HIDDEN_CLIP) ? 1.0f : 0.0f;
    }
    
    public:
    bool quantizeHidden = true;
    DenseNetwork()
        : W1(DENSE_INPUT * HIDDEN_SIZE),
          gradW1(DENSE_INPUT * HIDDEN_SIZE, 0.0f),
          mW1(DENSE_INPUT * HIDDEN_SIZE, 0.0f),
          vW1(DENSE_INPUT * HIDDEN_SIZE, 0.0f) {

        std::mt19937 rng(std::random_device{}());

        // he initialization for relu hidden layer
        std::normal_distribution<float> dist1(
            0.0f, std::sqrt(2.0f / DENSE_INPUT)
        );

        for (float& w : W1)
            w = dist1(rng);

        // initialize output weights
        std::normal_distribution<float> dist2(
            0.0f, std::sqrt(1.0f / HIDDEN_SIZE)
        );

        for (float& w : W2)
            w = dist2(rng);
    }

    void save(std::ostream& os) const {
        os.write(reinterpret_cast<const char*>(W1.data()), static_cast<std::streamsize>(W1.size() * sizeof(float)));
        os.write(reinterpret_cast<const char*>(b1.data()), static_cast<std::streamsize>(sizeof(b1)));
        os.write(reinterpret_cast<const char*>(W2.data()), static_cast<std::streamsize>(sizeof(W2)));
        os.write(reinterpret_cast<const char*>(&b2), sizeof(b2));
    }
    void load(std::istream& is) {
        is.read(reinterpret_cast<char*>(W1.data()), static_cast<std::streamsize>(W1.size() * sizeof(float)));
        is.read(reinterpret_cast<char*>(b1.data()), static_cast<std::streamsize>(sizeof(b1)));
        is.read(reinterpret_cast<char*>(W2.data()), static_cast<std::streamsize>(sizeof(W2)));
        is.read(reinterpret_cast<char*>(&b2), sizeof(b2));
    }

    
float forward(const DenseInput& input,DenseCache& cache,ActivationStats* stats = nullptr) const {

        cache.input = input;

        // input -> hidden
        for (int i = 0; i < HIDDEN_SIZE; i++) {

            float z = b1[i];

            for (int j = 0; j < DENSE_INPUT; j++) {
                z += W1[i * DENSE_INPUT + j] * input[j];
            }

            cache.hiddenZ[i] = z;
            // UINT8 fake quantization (quantize -> dequantize)
            float h = std::max(0.0f, z);
            if (stats) stats->add(h);

            if (quantizeHidden) {
                h = std::min(h, HIDDEN_CLIP);
                int q = static_cast<int>(std::round(h * HIDDEN_SCALE));
                q = std::clamp(q, 0, 255);
                h = q / HIDDEN_SCALE;
            }

            cache.hiddenA[i] = h;

        }

        // hidden -> output
        float output = b2;

        for (int i = 0; i < HIDDEN_SIZE; i++) {
            output += W2[i] * cache.hiddenA[i];
        }

        return output;
    }


    // dLoss/dPrediction is supplied by the loss function.
    DenseInput backward(
        const DenseCache& cache,
        float dLoss
    ) {

        std::array<float, HIDDEN_SIZE> hiddenDelta{};

        // Output -> Hidden
        gradB2 += dLoss;

        for (int i = 0; i < HIDDEN_SIZE; i++) {
            gradW2[i] += dLoss * cache.hiddenA[i];

            float derivative = quantizeHidden? hiddenDerivative(cache.hiddenZ[i]): reluDerivative(cache.hiddenZ[i]);

            hiddenDelta[i] = dLoss * W2[i] * derivative;
        }

        // Hidden -> Input
        DenseInput inputGradient{};

        for (int i = 0; i < HIDDEN_SIZE; i++) {

            float delta = hiddenDelta[i];

            gradB1[i] += delta;

            for (int j = 0; j < DENSE_INPUT; j++) {

                int index = i * DENSE_INPUT + j;

                gradW1[index] += delta * cache.input[j];

                inputGradient[j] += W1[index] * delta;
            }
        }

        return inputGradient;
    }

    void applyGradients(float learningRate, int batchSize) {

        assert(batchSize > 0);

        const float inv = 1.0f / batchSize;
        const AdamStep adam(learningRate, ++adamStep);

        for (size_t i = 0; i < W1.size(); i++) {
            adam.update(W1[i], mW1[i], vW1[i], gradW1[i] * inv);
            gradW1[i] = 0.0f;
        }

        for (int i = 0; i < HIDDEN_SIZE; i++) {
            adam.update(b1[i], mB1[i], vB1[i], gradB1[i] * inv);
            gradB1[i] = 0.0f;

            adam.update(W2[i], mW2[i], vW2[i], gradW2[i] * inv);
            gradW2[i] = 0.0f;
        }

        adam.update(b2, mB2, vB2, gradB2 * inv);
        gradB2 = 0.0f;
    }
};

}