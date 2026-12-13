#pragma once

#include "training_data.hpp"
#include "feature_transformer.hpp"
#include "dense_network.hpp"

#include <vector>
#include <cassert>

namespace nnue {

class Trainer {
private:
    FeatureTransformer& transformer;
    DenseNetwork& denseNetwork;

    static float crelu(float x)  { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
    static float creluD(float x) { return (x > 0.0f && x < 1.0f) ? 1.0f : 0.0f; }
    
    // forward pass raw accumulators are returned for the backward mask
    float forward(const TrainingSample& s,DenseCache& cache,Accumulator& stmRaw,Accumulator& nstmRaw,ActivationStats* stats = nullptr) const{
        stmRaw = transformer.transform(s.stmFeatures);
        nstmRaw = transformer.transform(s.nstmFeatures);

        DenseInput input{};
        for (int i = 0; i < ACCUMULATOR_SIZE; i++) {
            input[i] = crelu(stmRaw[i]);
            input[i + ACCUMULATOR_SIZE] = crelu(nstmRaw[i]);
        }
        return denseNetwork.forward(input, cache,stats);
    }

public:
    Trainer(FeatureTransformer& ft, DenseNetwork& dense) : transformer(ft), denseNetwork(dense) {}

    float trainBatch(const std::vector<TrainingSample>& data, size_t begin, size_t end, float learningRate) {
        assert(begin < end);
        assert(end <= data.size());

        const int batchSize = static_cast<int>(end - begin);
        float totalLoss = 0.0f;

        for (size_t k = begin; k < end; k++) {
            const TrainingSample& sample = data[k];

            DenseCache cache;
            Accumulator stmRaw, nstmRaw;
            const float prediction = forward(sample, cache, stmRaw, nstmRaw);

            const float error = prediction - sample.target;
            totalLoss += 0.5f * error * error;

            const DenseInput inputGradient = denseNetwork.backward(cache, error);

            // gradient through the clipped relu only units strictly inside (0,1) pass it on 
            // as anything above 1 does not matter for this particular acivation since reducing it will still give same activation 
            Accumulator stmGrad{}, nstmGrad{};
            for (int i = 0; i < ACCUMULATOR_SIZE; i++) {
                stmGrad[i]  = inputGradient[i]*creluD(stmRaw[i]);
                nstmGrad[i] = inputGradient[i + ACCUMULATOR_SIZE]*creluD(nstmRaw[i]);
            }

            transformer.accumulateGradients(sample.stmFeatures,stmGrad);
            transformer.accumulateGradients(sample.nstmFeatures, nstmGrad);
        }

        transformer.applyGradients(learningRate, batchSize);
        denseNetwork.applyGradients(learningRate, batchSize);

        return totalLoss / batchSize;
    }

    // validation
    float evaluateMSE(const std::vector<TrainingSample>& data, size_t begin, size_t end) const {
        assert(begin < end);
        assert(end <= data.size());

        float totalLoss = 0.0f;
        for (size_t i = begin; i < end; i++) {
            DenseCache cache;
            Accumulator a, b;
            const float error = forward(data[i], cache, a, b) - data[i].target;
            totalLoss += 0.5f * error * error;
        }
        return totalLoss / static_cast<float>(end - begin);
    }

    // eval in centipawns side to move POV
    float predictCp(const TrainingSample& s) const {
        DenseCache cache;
        Accumulator a, b;
        return forward(s, cache, a, b) * CP_SCALE;
    }

    void calibrate(const std::vector<TrainingSample>& data,size_t begin,size_t end,ActivationStats& stats) const {

        assert(begin < end);
        assert(end <= data.size());

        for (size_t i = begin; i < end; i++) {

            DenseCache cache;
            Accumulator stmRaw, nstmRaw;

            forward(data[i],cache,stmRaw,nstmRaw,&stats);
        }
    }
};

}  // namespace nnue
