# Testing and benchmarking

- [Quick check](#quick-check)
- [Perft: move generator correctness](#perft-move-generator-correctness)
- [Search benchmark](#search-benchmark)
- [NNUE consistency check](#nnue-consistency-check)
- [Sanitizers](#sanitizers)
- [Engine testing workflow](#engine-testing-workflow)
- [Known limitations](#known-limitations)

## Quick check

```bash
make test
```

`tests/run_tests.py` runs 29 checks in a few seconds:

- 6 perft positions (below) through `go perft`.
- 21 malformed commands and FENs (bad numbers, impossible positions, an over-long move list). After each one the engine must survive, answer `isready` and still return a `bestmove`.
- `go depth 200` and negative clock values must still return a `bestmove`.

The script prints `all passed` or the number of failures and exits accordingly.

## Perft: move generator correctness

`perft.cpp` provides `perft(board, depth)`, which bulk-counts leaf nodes at depth 1, and `perftRoot(board, depth)`, which prints a **divide** (node counts per root move) followed by the total:

```text
position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1
go perft 4
```

The last line is `Nodes: 4085603`. The divide omits the promotion letter, so the four promotions of one pawn print alike.

The move generator reproduces the reference node counts of the standard perft suite:

| Position | FEN | Depth | Nodes |
|---|---|---|---|
| Start position | `rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1` | 5 | 4,865,609 |
| "Kiwipete" | `r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1` | 4 | 4,085,603 |
| Position 3 | `8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1` | 5 | 674,624 |
| Position 4 | `r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1` | 4 | 422,333 |
| Position 5 | `rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8` | 4 | 2,103,487 |
| Position 6 | `r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10` | 4 | 3,894,594 |

These positions exercise castling, en passant, promotions (including under-promotion), pins and discovered checks.

## Search benchmark

Two benchmarks exist, and they measure different things:

| Command | Measures |
|---|---|
| `./engine bench [depth]` (command line, default depth 11) | A fixed single-threaded search over eight positions. Prints total nodes and nodes per second |
| `bench [depth]` (inside UCI, default depth 7) | Perft speed from the current position, that is move generation only |

The search benchmark is deterministic: it uses one thread, a fixed depth and a 16 MB table, so the node count depends only on the source code and the network. That makes it a regression signature. With the bundled `net.bin`, depth 11 searches **2,375,110 nodes** and depth 9 searches **512,123 nodes**. If a change to the search, evaluation or network alters these numbers, behavior has changed. Update the figures here when that is intended. Nodes per second depends on the hardware, so compare speed only between builds on the same machine.

Equal node counts across builds also show that two builds compute the same evaluations. The AVX2 plus VNNI, plain AVX2 and scalar NNUE kernels, a profile-guided build, and GCC 13 and Clang 18 builds all report 512,123 nodes at depth 9:

```bash
make EXE=ax-native
make ARCH=x86-64-avx2 EXE=ax-avx2
make ARCH=none EXE=ax-scalar
./ax-native bench 9 && ./ax-avx2 bench 9 && ./ax-scalar bench 9
```

## NNUE consistency check

The accumulators are updated incrementally, so a bug in the update rules would silently skew the evaluation. A debug build with `NNUE_VERIFY` recomputes both perspectives from scratch after every move and compares them with the incremental result. Because the arithmetic is integer, they must match exactly, and the engine aborts with the offending FEN otherwise.

```bash
make CXXFLAGS="-O2 -std=c++17 -DNNUE_VERIFY" EXE=ax-verify
./ax-verify bench 10
```

The benchmark positions include castling, en passant and promotions, so all the special update paths are exercised. Run it again after any change to `makeMove`, `push` or the feature mapping.

## Sanitizers

Thread safety matters because the transposition table is shared without locks, so the code is run under ThreadSanitizer, and under AddressSanitizer and UBSan for memory and undefined behavior:

```bash
make clean && make CXXFLAGS="-O1 -g -std=c++17 -fsanitize=thread"
make clean && make CXXFLAGS="-O1 -g -std=c++17 -fsanitize=address,undefined"
```

Then drive the sanitized binary with a multi-threaded search that includes a mid-search `stop`:

```text
setoption name Threads value 4
position startpos moves e2e4 c7c5 g1f3
go movetime 2500
stop
go depth 9
```

The checked runs reported no ThreadSanitizer warnings, and the full `make test` suite passes under AddressSanitizer and UBSan. Run `make clean` afterwards so the sanitized binary is not reused.

## Engine testing workflow

- **UCI smoke test:** `uci`, `isready`, `position startpos`, `go depth 8`. You should see `info` lines and a `bestmove`.
- **Tactics:** feed mate-in-N and tactical FENs with `go depth N` and confirm `score mate N` and the expected principal variation.
- **Network sanity:** the `uci` output should contain `evaluation: NNUE`. `setoption name UseNNUE value false` switches to the classical evaluator for A/B comparisons.
- **Playing strength:** use Cute Chess (`cutechess-cli`) for repeatable engine-versus-engine matches at fixed time controls, with the same opening set and hardware, and compare builds before and after a change. Check for losses on time before trusting a result.
- **Threads and pondering:** test `stop` and `quit` during searches with `Threads` above 1, and verify pondering in your GUI before relying on it.

## Known limitations

1. **Time safety.** The clock budget charges `Move Overhead` (default 30 ms) for every remaining move, but the engine cannot measure your GUI's real latency. If the delay between `go` and the GUI receiving `bestmove` is larger than the option, the difference is paid out of the clock on every move, and short games can still be lost on time. Measure it and raise `Move Overhead`. In single-thread self-play at 4s+0.04s with simulated latency, the default of 30 ms lost 5 of 6 games at 35 ms latency and none at 20 ms, while 50 ms lost none at 35 ms latency.
2. **Search.** Quiescence does not search non-capture promotions. The pruning margins and the reduction table were set before the NNUE integration and have not been retuned for it (see the note above `initLMR` in `search.cpp`).
3. **Unsupported UCI features:** `go mate`, `go searchmoves`, `debug`, `register`, `MultiPV`, `UCI_Chess960` and `seldepth` output.
4. **Not implemented:** opening book and endgame tablebases.
5. **NNUE.** There is one network and no king buckets. The SIMD kernels target x86-64, and other architectures use the scalar kernel. The hidden layer is evaluated in float32. The Stockfish labeling scripts used for the shipped network are not in the repository (see [`nnue.md`](nnue.md#step-2-label-with-stockfish-external)).
6. **Compiler:** GCC or Clang only (tested with GCC 13 and Clang 18).
