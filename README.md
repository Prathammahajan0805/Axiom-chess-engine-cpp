# Axiom

[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)](https://isocpp.org/)
[![Protocol: UCI](https://img.shields.io/badge/protocol-UCI-informational)](https://www.shredderchess.com/download/div/uci.zip)
[![License: GPL v3](https://img.shields.io/badge/license-GPLv3-blue)](LICENSE)

A UCI chess engine written from scratch in C++17, with a neural network evaluation (NNUE) that I trained myself. It covers the whole stack: legal move generation on magic bitboards, a modern alpha-beta search, a lockless transposition table shared by multiple threads, and the machine learning pipeline behind the evaluation, from self-play data generation to SIMD integer inference.

## Highlights

- **Custom NNUE, end to end.** HalfKP input (40,960 features), two 256-wide accumulators updated incrementally on every move, and a 512-128-1 dense network. Trained with my own C++ trainer on 10 million self-play positions labeled by Stockfish.
- **SIMD inference.** int16 accumulators and int8 dense weights, with AVX2 and AVX-VNNI kernels and a portable scalar fallback. All three kernels search identical node counts on the built-in benchmark.
- **Verified move generation.** Strictly legal generation with pin and check masks, checked against six standard perft positions.
- **Modern search.** Principal variation search, aspiration windows, null-move pruning, ProbCut, late move reductions, singular extensions, SEE pruning, and history, continuation and correction heuristics.
- **Parallel search.** Lazy SMP with a lockless, XOR-verified transposition table, clean under ThreadSanitizer.
- **Tested and documented.** 29 automated checks, AddressSanitizer, UBSan and TSan runs, a debug mode that checks every incremental NNUE update against a full rebuild, and internals documented in `docs/`.

```mermaid
flowchart LR
    GUI[UCI GUI] --> UCI[uci.cpp] --> T[Search threads<br/>Lazy SMP]
    T --> S[PVS and quiescence]
    S --> E[NNUE evaluation<br/>classical fallback]
    S --> TT[(Lockless<br/>transposition table)]
    S --> MG[Legal move generation<br/>magic bitboards]
```

## Technologies and where to find them

| Area | Technologies | Look at |
|---|---|---|
| Language and build | C++17, GNU Make, GCC and Clang, LTO, profile-guided optimization | `Makefile` |
| Move generation | Bitboards, magic bitboards, pin and check masks, Zobrist hashing | `src/movegen.cpp`, `src/attacks.cpp` |
| Search | Iterative deepening, PVS, quiescence, LMR, ProbCut, singular extensions, SEE, time management | `src/search.cpp`, `src/see.cpp` |
| Concurrency | `std::thread`, `std::atomic`, Lazy SMP, lockless hash table | `src/TT.cpp`, `src/uci.cpp` |
| Evaluation | NNUE (HalfKP), incremental accumulators, int16 and int8 quantization, AVX2 and AVX-VNNI intrinsics | `src/evaluation_nnue.cpp` |
| Machine learning | C++ trainer (Adam, fake quantization), self-play data generator, Stockfish labeling | `src/training/` |
| Protocol and tooling | UCI, Cute Chess, Python 3 test harness | `src/uci.cpp`, `tests/` |
| Quality | Perft suite, ASan, UBSan, TSan, `NNUE_VERIFY` consistency mode | `docs/testing.md` |
| Documentation | Mermaid diagrams, architecture and NNUE write-ups | `docs/` |

## Quick start

```bash
git clone https://github.com/Prathammahajan0805/Axiom-chess-engine-cpp.git
cd Axiom-chess-engine-cpp
make                      # builds Axiom-nnue-1-v2.0.0 (use EXE=name to rename)
make test                 # perft and robustness checks
./Axiom-nnue-1-v2.0.0
```

The trained network ships in `src/nnue/net.bin` and is found automatically. Then talk UCI:

```text
uci
position startpos
go movetime 2000
```

Axiom works with any UCI GUI such as Cute Chess or Arena. Build options (`ARCH`, `pgo`, Windows), every UCI command and option, and troubleshooting are in [`docs/usage.md`](docs/usage.md).

## Documentation

| Document | Contents |
|---|---|
| [`docs/usage.md`](docs/usage.md) | Building, UCI commands and options, GUI setup, troubleshooting |
| [`docs/architecture.md`](docs/architecture.md) | Board, move generation, transposition table, search, time management, classical evaluation |
| [`docs/nnue.md`](docs/nnue.md) | Network design, data generation, training, file format, quantized inference |
| [`docs/testing.md`](docs/testing.md) | Perft, benchmarks, sanitizers, NNUE verification, known limitations |
| [`CHANGELOG.md`](CHANGELOG.md) | Release history |

## Repository layout

```text
src/            engine: board, move generation, search, TT, evaluation, UCI
src/nnue/       trained network (net.bin) and HalfKP feature mapping
src/training/   data generator, trainer, calibration and test tools
docs/           architecture, NNUE, testing and usage guides
tests/          perft and robustness suite
mailbox/        early mailbox prototype, kept for history
```

## Author and license

Written by **Pratham Mahajan**. Released under the [GNU General Public License v3](LICENSE). Bug reports and reproducible test positions are welcome.
