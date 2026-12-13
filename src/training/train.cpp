#include "trainer.hpp"
#include "lr_schedule.hpp"
#include "net_io.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace nnue;

// loss = 0.5 * err^2 in units of cp_scale centipawns  to  rmse in centipawns
static double rmseCp(double loss) { return std::sqrt(2.0 * loss) * CP_SCALE; }

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: train data.txt [epochs] [base_lr] [batch] [gamma] [step_epochs] [out]\n");
        return 1;
    }
    const int epochs = argc > 2 ? std::atoi(argv[2]) : 20;
    StepDecay sched;
    sched.base       = argc > 3 ? static_cast<float>(std::atof(argv[3])) : 1e-3f;
    const size_t batch = argc > 4 ? static_cast<size_t>(std::atoi(argv[4])) : 256;
    sched.gamma      = argc > 5 ? static_cast<float>(std::atof(argv[5])) : 0.3f;
    sched.stepEpochs = argc > 6 ? std::atoi(argv[6]) : 5;
    const std::string outPath = argc > 7 ? argv[7] : "net.bin";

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

    // baseline always predict the average
    double mean = 0;

    for (size_t i = 0; i < nTrain; i++)
         mean += data[i].target;
    
    mean /= static_cast<double>(nTrain);

    double baseLoss = 0;

    for (size_t i = nTrain; i < data.size(); i++) {
        const double e=data[i].target-mean;
        baseLoss+=0.5*e*e;
    }
    baseLoss/=static_cast<double>(nVal);
    std::printf("train %zu / validation %zu  baseline val loss %.5f (rmse %.0f cp)\n", nTrain, nVal, baseLoss, rmseCp(baseLoss));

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

    std::printf("P50:    %.6f\n", percentile(0.50));
    std::printf("P90:    %.6f\n", percentile(0.90));
    std::printf("P99:    %.6f\n", percentile(0.99));
    std::printf("P99.9:  %.6f\n", percentile(0.999));
    std::printf("P99.99: %.6f\n", percentile(0.9999));

    std::vector<size_t> order(nTrain);
    for (size_t i=0;i<nTrain;i++)
        order[i]=i;
    std::vector<TrainingSample> shuffled(nTrain);   // reshuffled copy each epoch

    float best=1e9f;
    for (int e=0;e<epochs;e++) {
        const float lr=sched.at(e);
        const auto t0=std::chrono::steady_clock::now();

        std::shuffle(order.begin(), order.end(), rng);
        for (size_t i = 0; i < nTrain; i++) 
            shuffled[i]=data[order[i]];

        double sum=0;
        size_t nb=0;
        for (size_t i=0;i<nTrain;i+=batch){
            sum+=trainer.trainBatch(shuffled, i, std::min(i + batch, nTrain), lr);
            nb++;
        }
        const float val = trainer.evaluateMSE(data, nTrain, data.size());
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

        bool saved = false;
        if (std::isfinite(val) && val < best) { 
            best = val; 
            saved = saveNet(outPath, ft, dense);
        }

        std::printf("epoch %3d/%d  lr %.1e  train %.5f  val %.5f (rmse %3.0f cp)%s  %.0fs\n", e + 1, epochs, lr,
                    sum / static_cast<double>(nb), val, rmseCp(val),
                    saved ? "  saved" : "", secs);
        std::fflush(stdout);
        if (!std::isfinite(val)) { 
            std::fprintf(stderr, "loss is NaN - lower the learning rate and restart\n"); 
            return 2; 
        }
    }

    // self check reload the saved file into fresh objects and recompute the validation loss
    FeatureTransformer ft2;
    DenseNetwork dense2;
    if (!loadNet(outPath, ft2, dense2)) { 
        std::fprintf(stderr, "could not reload %s\n", outPath.c_str()); 
        return 3; 
    }
    Trainer check(ft2, dense2);
    std::printf("reloaded %s: val loss %.5f (best during training %.5f)\n", outPath.c_str(),
                check.evaluateMSE(data, nTrain, data.size()), best);
    return 0;
}