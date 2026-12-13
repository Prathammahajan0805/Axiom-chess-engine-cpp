#include "trainer.hpp"
#include "net_io.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <cstdint>
using namespace nnue;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: train data.txt [epochs] [base_lr] [batch] [gamma] [step_epochs] [out]\n");
        return 1;
    }

    auto tLoad = std::chrono::steady_clock::now();
    std::vector<TrainingSample> data = loadTrainingFile(argv[1]);

    if (data.size() < 100) { 
        std::fprintf(stderr, "not enough data (%zu)\n", data.size()); 
        return 1; 
    }

    std::printf("loaded %zu samples in %.0fs (%.0f MB in memory)\n", data.size(),std::chrono::duration<double>(std::chrono::steady_clock::now() - tLoad).count(),data.size() * sizeof(TrainingSample) / 1e6);

    std::mt19937 rng(42);
    std::shuffle(data.begin(), data.end(), rng);
    const size_t nVal = std::max<size_t>(data.size() / 20, 1);   // 5percent validation never trained on
    const size_t nTrain = data.size() - nVal;

    FeatureTransformer ft;
    DenseNetwork dense;
    Trainer trainer(ft, dense);
    ActivationStats stats;
    if (!loadNet("net_fp32.bin", ft, dense)) {
        std::fprintf(stderr, "Failed to load calibration network\n");
        return 1;
    }
    trainer.calibrate(data,nTrain,data.size(),stats);
    std::printf("\n=== Hidden Activation Calibration ===\n");
    std::printf("Count: %llu\n",
        static_cast<unsigned long long>(stats.count));

    std::printf("Min: %.6f\n", stats.minimum);
    std::printf("Max: %.6f\n", stats.maximum);
    std::printf("Mean: %.6f\n", stats.mean());
    std::printf("Stddev: %.6f\n", stats.stddev());

    std::sort(stats.values.begin(), stats.values.end());

    auto percentile = [&](double p) {
        size_t index = static_cast<size_t>(
            p * (stats.values.size() - 1)
        );
        return stats.values[index];
    };

    std::printf("\n=== UINT8 Quantization Analysis ===\n");

    const float thresholds[] = {8.0f, 12.0f, 16.0f};

    for (float T : thresholds) {
        const float scale = 255.0f / T;

        uint64_t clipped = 0;
        double squaredError = 0.0;
        float maxError = 0.0f;

        for (float h : stats.values) {
            if (h > T)
                clipped++;

            // Clip, quantize, then dequantize
            float clippedH = std::min(h, T);
            int q = static_cast<int>(std::round(clippedH * scale));
            q = std::clamp(q, 0, 255);

            float reconstructed = q / scale;

            float error = std::abs(h - reconstructed);

            squaredError += static_cast<double>(error) * error;
            maxError = std::max(maxError, error);
        }

        double clipPercent =
            100.0 * clipped / stats.values.size();

        double mse =
            squaredError / stats.values.size();

        std::printf("\nThreshold: %.1f\n", T);
        std::printf("Scale: %.4f\n", scale);
        std::printf("Clipped: %llu (%.6f%%)\n",
            static_cast<unsigned long long>(clipped),
            clipPercent);
        std::printf("MSE: %.8f\n", mse);
        std::printf("RMSE: %.8f\n", std::sqrt(mse));
        std::printf("Max absolute error: %.6f\n", maxError);
    }
    std::printf("P50:    %.6f\n", percentile(0.50));
    std::printf("P90:    %.6f\n", percentile(0.90));
    std::printf("P99:    %.6f\n", percentile(0.99));
    std::printf("P99.9:  %.6f\n", percentile(0.999));
    std::printf("P99.99: %.6f\n", percentile(0.9999));
    dense.quantizeHidden = false;
    float fp32Loss = trainer.evaluateMSE(data, nTrain, data.size());

    dense.quantizeHidden = true;
    float quantLoss = trainer.evaluateMSE(data, nTrain, data.size());

    std::cout<<"fp32Loss: "<<fp32Loss;
    std::cout<<"quantloss: "<<quantLoss;
    return 0;
}