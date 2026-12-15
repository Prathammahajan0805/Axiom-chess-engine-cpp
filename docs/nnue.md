# Axiom NNUE: architecture, training and inference

Axiom evaluates positions with an **NNUE** (efficiently updatable neural network) trained in this repository. The network uses HalfKP features, an incrementally updated feature transformer and a small dense network. Inference is integer based and vectorized with AVX2 or AVX-VNNI where available.

| Property | Value |
|---|---|
| Input features | 40,960 (HalfKP, kings excluded) |
| Feature transformer | 40,960 to 256, one accumulator per perspective |
| Dense network | 512 inputs, 128 hidden units (ReLU), 1 output |
| Output | Centipawns from the side to move's point of view, clamped to plus or minus 3000 |
| Network file | `src/nnue/net.bin`, 42,207,260 bytes, float32 on disk, quantized when loaded |
| Training data | 10 million self-play positions labeled with Stockfish |
| Inference | int16 accumulators, int8 dense weights, AVX2 or AVX-VNNI kernels, scalar fallback |

Contents: [Architecture](#1-network-architecture) | [Features](#2-halfkp-features) | [Accumulators](#3-feature-transformer-and-accumulators) | [Dense network](#4-dense-network) | [Inference](#5-quantized-inference) | [File format](#6-network-file-format) | [Training](#7-training-pipeline) | [Integration](#8-engine-integration) | [Next steps](#9-possible-next-steps)

## 1. Network architecture

```mermaid
flowchart TD
    A[Chess position] --> B[HalfKP feature extraction]
    B --> C1[White perspective features]
    B --> C2[Black perspective features]
    C1 --> D1[White accumulator<br/>256 values]
    C2 --> D2[Black accumulator<br/>256 values]
    D1 --> E[Order by side to move]
    D2 --> E
    E --> F[Clipped ReLU, concatenate<br/>512 inputs]
    F --> G[Dense layer<br/>128 units, ReLU]
    G --> I[Output layer<br/>1 unit]
    I --> J[Centipawn evaluation]
```

Both perspectives share one feature transformer. The side to move's accumulator comes first in the dense input, and the trainer uses exactly the same order.

## 2. HalfKP features

A feature describes one non-king piece relative to one king:

- the perspective being evaluated (white or black),
- that perspective's king square,
- the piece type (pawn, knight, bishop, rook or queen) and whether it belongs to the perspective's side or the opponent,
- the piece's square.

The index is computed in `src/nnue/features.hpp` (engine) and `src/training/features.hpp` (trainer), both with the same formula:

```cpp
index = ((orientedKing * 10 + relativeColor * 5 + pieceType) * 64) + orientedPiece;
```

Squares are oriented per perspective: black sees the board flipped vertically (`square ^ 56`), so both sides learn from the same viewpoint. There are 64 king squares, 10 piece kinds (5 types times 2 relative colors) and 64 piece squares, which gives 64 x 10 x 64 = 40,960 features.

The input is sparse. At most 30 features are active per perspective (every non-king piece), so the transformer never multiplies a dense 40,960-element vector.

## 3. Feature transformer and accumulators

For one perspective, with active feature set $F$:

$$A = b + \sum_{i \in F} W_i$$

where $b$ is the 256-element bias and $W_i$ is the weight row of feature $i$. The result is clipped to $[0, 1]$ before it enters the dense layer.

### Incremental updates

Making a move changes only a few features, so the engine keeps one accumulator pair per search ply and derives the child from its parent instead of recomputing it (`push` in `src/evaluation_nnue.cpp`):

| Move | Update for each perspective |
|---|---|
| Quiet move | subtract the moved piece on its origin, add it on its destination |
| Capture | additionally subtract the captured piece |
| En passant | subtract the captured pawn on its real square, not the destination |
| Promotion | add the promoted piece type on the destination |
| Castling | the king is not a feature, but the rook that jumps over it is, so the opponent's accumulator moves the rook feature |
| King move | the moving side's own features all depend on its king square, so that perspective is rebuilt from scratch (at most 30 row additions) |
| Null move | copy the parent accumulator |

Unmaking a move needs no work, because accumulators are stored per ply (`board.ply - rootPly`) and the search simply steps back. The root accumulator is built once per search with `refreshRoot`. Each search thread owns its own stack of 136 accumulators (1,024 bytes each).

A debug build with `-DNNUE_VERIFY` recomputes every accumulator from scratch after each move and aborts, printing the FEN, if the incremental result differs by even one unit. See [testing](testing.md#nnue-consistency-check).

## 4. Dense network

The two clipped accumulators are concatenated, side to move first:

$$X = [\,\operatorname{clip}(A_{\text{stm}}, 0, 1),\ \operatorname{clip}(A_{\text{nstm}}, 0, 1)\,]$$

$$H = \operatorname{ReLU}(W_1 X + b_1) \qquad y = W_2 H + b_2 \qquad \text{eval}_{cp} = 400\,y$$

$W_1$ is 128 x 512, $W_2$ has 128 entries. The training targets are scaled by the same factor of 400, so the network's output unit is 400 centipawns.

## 5. Quantized inference

The file stores float32 weights. They are converted to integers once, when the network is loaded (`loadFile` in `src/evaluation_nnue.cpp`):

| Stage | Representation |
|---|---|
| Feature transformer weights and bias | int16, scale 127 |
| Accumulator | int16, so 1.0 is stored as 127 |
| Clipped ReLU output | uint8, `clamp(acc, 0, 127)` |
| Dense layer 1 weights | int8, one scale per hidden unit chosen so its largest weight uses the full int8 range |
| Dense layer 1 accumulation | int32, product of uint8 and int8 |
| Hidden activation and output layer | float32: the int32 sum is rescaled, passed through ReLU, then dotted with the output weights |

The result is multiplied by 400, rounded and clamped to plus or minus 3000 centipawns so it can never collide with mate scores.

Safety checks at load time reject a file with a wrong magic number or shape, truncated or trailing data, NaN or infinity, or feature-transformer weights large enough that 30 active features could overflow an int16 accumulator.

### Kernels

The kernel is chosen at compile time from the target instruction set (see [`usage.md`](usage.md#choosing-arch)):

| Kernel | Used when | Dense dot product |
|---|---|---|
| AVX2 with VNNI | AVX-VNNI, or AVX512-VNNI with AVX512VL, is enabled | `vpdpbusd` |
| AVX2 | AVX2 is enabled | `vpmaddubsw` plus `vpmaddwd` |
| Scalar | otherwise | plain C++ loops, same summation order |

Accumulator updates process 64 int16 values per loop iteration in four AVX2 registers and prefetch the weight rows they will need. Weight rows are 64-byte aligned and contiguous per feature. All three kernels were checked to search exactly the same number of nodes on the benchmark, which means they compute the same evaluations.

## 6. Network file format

```text
offset  size            content
0       4               magic "AXNN"
4       5 x int32       version (1), features (40960), accumulator size (256),
                        dense input size (512), hidden size (128)
24      float32[]       feature transformer weights, 40960 x 256, one row per feature
        float32[256]    feature transformer bias
        float32[]       dense layer 1 weights, 128 x 512, one row per hidden unit
        float32[128]    dense layer 1 bias
        float32[128]    output weights
        float32[1]      output bias
```

The total is 24 + 4 x 10,551,809 = 42,207,260 bytes, which is exactly the size of `src/nnue/net.bin`. The trainer (`net_io.hpp`) and the engine loader agree on this layout, so a freshly trained file can be loaded with the `EvalFile` option without conversion.

## 7. Training pipeline

The whole pipeline is C++ and lives in `src/training/`. It reuses the engine's board, move generator and search.

```mermaid
flowchart LR
    A[datagen<br/>self-play] -->|positions and results| B[Stockfish labeling<br/>external]
    B -->|positions and centipawns| C[train<br/>Adam, fake quantization]
    C -->|network file| D[calibrate<br/>activation statistics]
    C -->|net.bin or EvalFile| E[Axiom engine]
```

### Building the tools

The tools link against the engine sources (everything except `main.cpp` and the magic generator):

```bash
SRCS=$(ls src/*.cpp | grep -v -e '/main.cpp' -e generateMagic_numbers.cpp)
FLAGS="-O3 -std=c++17 -march=native -DNDEBUG -pthread -Isrc"
g++ $FLAGS $SRCS src/training/datagen.cpp    -o datagen
g++ $FLAGS $SRCS src/training/train.cpp      -o train
g++ $FLAGS $SRCS src/training/calibration.cpp -o calibrate
g++ $FLAGS $SRCS src/training/nnue_test.cpp  -o nnue_test
```

### Step 1: generate positions (`datagen`)

`datagen` plays Axiom against itself and records positions. It uses the classical evaluation, because it never loads a network, and searches one thread per process with a node budget instead of a clock, so results do not depend on machine speed.

```bash
./datagen --out raw_1.txt --seed 1 --positions 1000000
```

Run several processes with different `--seed` and `--out` values to use all cores. An unknown flag such as `--help` prints every option. The important defaults:

| Setting | Default | Purpose |
|---|---|---|
| `--softnodes` | 2000 | Node budget per move, completes the depth that reaches it. The hard cap is 8 times this |
| `--random-plies` | 8 (plus 0 or 1) | Random opening moves, so games diverge. Openings whose first search is outside plus or minus 300 cp are rejected |
| `--rand-move` | 1% below ply 40 | Occasional random move for diversity, never recorded |
| `--keep` | 0.5 | Probability of keeping an eligible position |
| `--max-score` | 2500 | Positions evaluated outside plus or minus this are skipped |
| `--adj-score`, `--adj-plies` | 1200, 6 | Win adjudication: score beyond the threshold for six plies in a row, or a forced mate |
| `--max-ply` | 400 | Longer games count as draws |

A position is recorded only if it is quiet (the side to move is not in check and the chosen move is not a capture or promotion), not a mate score, and not a repeat of a position already written by this process. Games end by checkmate, stalemate, the fifty-move rule, insufficient material, threefold repetition, adjudication or the ply limit. Each line is written as `FEN;result`, where result is `1.0`, `0.5` or `0.0` from White's point of view.

### Step 2: label with Stockfish (external)

The trainer learns from engine scores, so the raw file is relabeled: every position is evaluated with Stockfish and the line is rewritten as

```text
<FEN>;<centipawns from the side to move's point of view>
```

The labeling scripts are not part of this repository. The trainer reads the number after the first semicolon as centipawns, so the unlabeled `datagen` output must not be passed to it directly. The network shipped in this repository was trained on 10 million positions produced this way.

### Step 3: train (`train`)

```bash
./train data.txt [epochs] [base_lr] [batch] [gamma] [step_epochs] [out]
./train data.txt 20 1e-3 256 0.3 5 net_qat.bin        # the defaults
```

| Aspect | Implementation |
|---|---|
| Samples | Both perspectives' feature lists and a target of `clamp(cp, -1000, 1000) / 400` |
| Loss | Half squared error, reported as RMSE in centipawns |
| Optimizer | Adam (beta1 0.9, beta2 0.999), with "lazy" updates that only touch feature rows seen in the batch, because 40,960 x 256 weights are too many to update every step |
| Learning rate | Step decay: multiplied by `gamma` every `step_epochs` epochs, floor 1e-6 |
| Validation | 5% of the data, shuffled with a fixed seed and never trained on. A "predict the mean" baseline is printed for reference |
| Fake quantization | The hidden layer is trained with uint8 fake quantization (clip at 16, 255 levels) so the network tolerates reduced precision. The gradient passes through the clipped range |
| Checkpointing | The file is written whenever validation loss improves, to a temporary file that is then renamed, so a crash never corrupts the previous best. At the end the file is reloaded and the validation loss recomputed as a self-check |

Initialization uses He initialization for the dense layer, seeded from `std::random_device`, so two runs are not bit-identical.

### Step 4: calibrate (`calibrate`)

```bash
./calibrate data.txt      # expects net_fp32.bin in the working directory
```

Measures the distribution of hidden activations on the validation split and the error that uint8 quantization would add at clip thresholds 8, 12 and 16, then compares floating-point and fake-quantized validation loss. The clip value of 16 that `train` simulates is one of these thresholds. The engine's current inference keeps the hidden layer in float32, as described in [section 5](#5-quantized-inference).

### Sanity tool (`nnue_test`)

```bash
./nnue_test data.txt 1e-3 5       # data file, learning rate, epochs
```

Checks that a position and its color-flipped twin produce identical feature sets (a test of the feature mapping and perspective handling), then runs a short from-scratch training session and prints training and validation loss so you can confirm that it falls. Always pass a learning rate: the built-in default is not suited to Adam.

### Putting a new network into the engine

Copy the file over `src/nnue/net.bin`, or leave the engine alone and select it at runtime:

```text
setoption name EvalFile value /path/to/net_qat.bin
```

The engine validates the file and keeps the previous network if loading fails. Check playing strength with controlled matches before replacing the shipped network, since validation loss alone does not guarantee a stronger engine.

## 8. Engine integration

- At startup `autoLoad` searches for `net.bin` (see [`usage.md`](usage.md#running-and-the-network-file)). The `UseNNUE` option switches between the network and the classical evaluator, and `EvalFile` loads another network.
- The search asks one function for a score (`evaluatePosition` in `src/search.cpp`). It returns the NNUE score when a network is loaded and enabled, and the classical score otherwise. Both are centipawns from the side to move's point of view, so no other search code depends on the evaluator.
- If the network file is missing or invalid, the engine keeps working with the classical evaluation and says so in the `uci` output.

## 9. Possible next steps

- A fully integer hidden layer, using the calibration data already collected.
- Larger or differently structured networks, for example king buckets or a wider accumulator.
- More and deeper labeled data.
- Retuning the search constants for the network. They predate the NNUE integration.
- Controlled playing-strength tests (for example SPRT matches) against earlier Axiom versions and external engines. The measure that matters is playing strength, not validation loss alone.
