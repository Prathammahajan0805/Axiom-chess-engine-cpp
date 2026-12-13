# Axiom NNUE — Architecture and Implementation

Axiom uses a **Neural Network Updated Efficiently (NNUE)** evaluation system implemented in C++17.

The network uses a HalfKP feature representation, a perspective-dependent feature transformer and a small fully connected neural network. The design is intended to provide a compact evaluation model that can be efficiently evaluated during alpha-beta search.

This document describes the network architecture, feature representation, training pipeline, model format and runtime integration.

## 1. Network architecture

The network consists of two major components:

1. **Feature Transformer:** Converts the chess position into two compact, perspective-dependent accumulator vectors.
2. **Dense Network:** Combines the transformed representations and predicts a centipawn evaluation.

```mermaid
flowchart TD
    A[Chess position] --> B[HalfKP feature extraction]
    B --> C1[White perspective features]
    B --> C2[Black perspective features]

    C1 --> D1[White accumulator<br/>256 neurons]
    C2 --> D2[Black accumulator<br/>256 neurons]

    D1 --> E[Perspective selection]
    D2 --> E

    E --> F[Concatenate STM and NSTM<br/>512 inputs]
    F --> G[Dense layer<br/>128 neurons]
    G --> H[ReLU]
    H --> I[Output layer<br/>1 neuron]
    I --> J[Centipawn evaluation]
```

| Component | Architecture |
|---|---|
| Feature representation | HalfKP |
| Feature transformer | 40960 → 256 per perspective |
| Accumulator size | 256 |
| Dense input | 512 |
| Hidden layer | 128 neurons |
| Hidden activation | ReLU |
| Output layer | 1 neuron |
| Output | Centipawn evaluation |

The two feature-transformer perspectives each produce a 256-element vector. The vectors are concatenated in side-to-move order before entering the dense network.

## 2. HalfKP feature representation

The network uses HalfKP features to describe the relationship between the friendly king and the other pieces on the board.

A feature is determined by:

- The perspective being evaluated.
- The friendly king's square.
- The piece type.
- The square occupied by that piece.

The king is used as the anchor for the feature representation. This allows the network to learn positional relationships relative to the friendly king.

The feature transformer uses:

```cpp
FEATURE_COUNT = 40960;
ACCUMULATOR_SIZE = 256;
```

Each perspective has its own accumulator.

The feature representation is sparse: only the features corresponding to the pieces currently on the board are active. This makes it possible to update the accumulator using changes to the position rather than treating the entire feature vector as a dense input.

### Perspective handling

The network evaluates the position from the side-to-move perspective.

The dense input is ordered as:

```text
[STM accumulator: 256]
[NSTM accumulator: 256]
```

This ordering is important because the dense network is trained with the same perspective convention.

The training pipeline converts target evaluations into side-to-move perspective as well.

## 3. Feature transformer

The feature transformer maps the sparse HalfKP feature representation into a 256-dimensional vector.

Conceptually, for one perspective:

\[
A = b + \sum_{i \in F} W_i
\]

Where:

- \(A\) is the accumulator.
- \(b\) is the feature-transformer bias.
- \(F\) is the set of active features.
- \(W_i\) is the learned weight vector for feature \(i\).

The accumulator is then clipped to the range \([0,1]\):

\[
A' = \operatorname{clip}(A,0,1)
\]

The resulting 256 values are used as the perspective's transformed representation.

### Accumulator updates

The feature representation is sparse, so position changes can be expressed as feature additions and removals.

Instead of recomputing the complete accumulator from every active feature after every move, an incremental implementation can update it by:

1. Identifying features that are no longer active.
2. Subtracting their corresponding weight vectors.
3. Identifying newly active features.
4. Adding their weight vectors.

This is particularly useful during search, where the engine repeatedly makes and unmakes moves.

## 4. Dense network

The two transformed perspective vectors are concatenated into a 512-element input:

\[
X = [A_{STM}, A_{NSTM}]
\]

The dense network contains a hidden layer with 128 neurons and a single output neuron.

### Hidden layer

\[
H = \operatorname{ReLU}(W_1X+b_1)
\]

Where:

- \(X\) is the 512-element input.
- \(W_1\) is the first dense weight matrix.
- \(b_1\) is the hidden-layer bias.
- \(H\) is the 128-element hidden activation.

ReLU is applied to the hidden layer:

\[
\operatorname{ReLU}(x)=\max(0,x)
\]

### Output layer

\[
y = W_2H+b_2
\]

The output is a scalar evaluation. The training and inference implementations use a centipawn output scale of 400:

\[
\text{evaluation}_{cp}=400y
\]

The result is interpreted from the side-to-move perspective.

## 5. Training pipeline

The network is trained outside the chess engine using a separate C++ training implementation.

The training process uses positions paired with centipawn evaluation targets.

### Data preparation

The current dataset preparation pipeline uses Python scripts:

1. Invoke Stockfish to evaluate positions and generate centipawn targets.
2. Convert evaluations into side-to-move perspective.
3. Remove duplicate positions.
4. Shuffle the dataset.
5. Split the dataset into training and validation sets.

The training implementation consumes the prepared dataset.

### Training

The trainer optimizes the feature-transformer and dense-network parameters using the training samples.

The validation set is used to monitor generalization and compare model quality during training.

The model is trained using floating-point parameters. The trained weights and biases are exported into the Axiom network file format.

### Training data considerations

The training dataset and the trained model are separate from the engine's source code.

Large datasets, temporary checkpoints and intermediate training artifacts should not be required to build or run the engine.

## 6. Network file format

The network is stored in a binary file:

```text
src/
└── nnue/
    └── net.bin
```

The current network format uses the `AXNN` magic identifier.

The header contains:

| Field | Description |
|---|---|
| Magic | `AXNN` |
| Version | Network format version |
| Feature count | Number of HalfKP features |
| Accumulator size | Feature-transformer output size |
| Dense input size | Concatenated perspective input size |
| Hidden size | Number of hidden neurons |

The header is followed by the network parameters:

1. Feature-transformer weights
2. Feature-transformer biases
3. First dense-layer weights
4. First dense-layer biases
5. Output-layer weights
6. Output-layer biases

The current format stores these parameters as 32-bit floating-point values.

The runtime loader reads the binary file and initializes the network parameters.

## 7. Runtime integration

The NNUE evaluator is integrated into the engine separately from the classical evaluator.

The search calls the evaluation interface rather than depending directly on the network implementation.

This separation allows Axiom to retain its classical evaluation while supporting neural evaluation.

The network is loaded during engine initialization. The model file is resolved relative to the executable's directory:

```text
<executable directory>/
└── src/
    └── nnue/
        └── net.bin
```

The network is evaluated from the side-to-move perspective, matching the convention expected by the search.

## 8. Quantization and inference optimization

The network's floating-point implementation provides a baseline for correctness and evaluation quality.

Quantization is being explored to reduce the computational cost of inference.

The planned quantization work includes:

- Integer feature-transformer weights and accumulators.
- Quantized feature-transformer activations.
- Quantized dense-layer weights.
- Quantized hidden activations.
- Integer dense-layer accumulation.

Quantization-aware training (QAT) is used to adapt the model to the numerical constraints of quantized inference.

The intended process is to retain floating-point master parameters during training, simulate quantization in the forward pass, and use a straight-through estimator for gradients where appropriate.

The quantized model must be validated against the floating-point baseline for both evaluation accuracy and playing strength.

**Quantization details and supported inference formats should be updated as the implementation is finalized.**

## 9. Development goals

The NNUE implementation is designed to evolve independently of the engine's search code.

Potential areas of further development include:

- More efficient incremental accumulator updates.
- Optimized integer inference.
- Improved training data generation.
- Larger or differently structured network architectures.
- Training and validation experiments.
- Playing-strength testing against previous Axiom versions and external engines.

The primary measure of improvement is not just validation loss, but actual playing strength under controlled engine testing.
