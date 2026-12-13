# AXIOM C++ Chess Engine

A **UCI-compatible chess engine written in C++17**, featuring a bitboard board representation, magic-bitboard sliding-piece attacks, fully legal move generation, modern alpha-beta search, and a neural network-based evaluation system (NNUE).

Axiom combines **NNUE evaluation with a sophisticated search framework**, including Principal Variation Search (PVS), pruning and reduction heuristics, a clustered transposition table, Lazy-SMP-style multithreading, and tournament-style time management.

The engine communicates through the [Universal Chess Interface (UCI)](https://www.shredderchess.com/download/div/uci.zip), making it compatible with chess GUIs and match runners such as Cute Chess and Arena.

---

## Table of contents

1. [Feature overview](#feature-overview)
2. [Quick start](#quick-start)
3. [Building](#building)
4. [Using the engine (UCI)](#using-the-engine-uci)
5. [Connecting to a GUI](#connecting-to-a-gui)
6. [Repository layout](#repository-layout)
7. [Input handling](#input-handling)
8. [Troubleshooting](#troubleshooting)
9. [Author and license](#author-and-license)

---

## Feature overview

| Area | What is implemented |
|---|---|
| **Board** | 12 piece bitboards, white/black/occupied bitboards, 64-square mailbox (`pieceOn`), FEN loading, incremental Zobrist and pawn hashes |
| **Move generation** | Fully legal generation with checker/pin detection, check masks, pin rays, en-passant discovered-check detection, castling rules, and all four promotion pieces |
| **Sliding attacks** | Magic bitboards for rooks and bishops with precomputed magic numbers; `line[][]` and `between[][]` lookup tables |
| **Search** | Iterative deepening, aspiration windows, Principal Variation Search, quiescence search, triangular PV table, mate-distance pruning |
| **Pruning / reductions** | Null-move pruning, reverse futility, razoring, ProbCut, futility pruning, late-move pruning, SEE pruning, late-move reductions, internal iterative reduction |
| **Extensions** | Check extension, singular extension |
| **Move ordering** | TT move, SEE-aware capture scoring, killers, counter-moves, butterfly history, continuation history, capture history |
| **Evaluation** | Neural Network Evaluation (NNUE), using a HalfKP feature representation and a 256-neuron feature transformer, followed by a dense neural network |
| **Classical evaluation** | Tapered PeSTO-style evaluation with mobility, pawn structure, king safety, rooks, threats, outposts, bishop pair, space, and imbalance |
| **NNUE training** | Custom C++ training pipeline, dataset processing, calibration, network inspection, and quantization-aware training development |
| **Draw detection** | Repetition, 50-move rule, insufficient material |
| **Transposition table** | Lockless, XOR-verified 16-byte entries in 4-entry cache-line clusters, depth-and-age replacement, mate-score normalisation, dynamically resizable |
| **Static exchange evaluation** | Iterative swap-list SEE with least-valuable-attacker and x-ray handling |
| **Time management** | Clock-based move budgets, soft and hard limits, best-move stability, score trend, node share, and easy-move exit |
| **Parallel search** | Configurable thread count, per-thread search state, shared transposition table |
| **Protocol** | UCI commands, including `uci`, `isready`, `ucinewgame`, `position`, `go`, `setoption`, `stop`, `ponderhit`, and `quit` |
| **Tooling** | Makefile, automated tests, perft/divide, speed benchmark, standalone magic-number generator, and NNUE network inspection tools |

---

## Quick start

Clone the repository:

```bash
git clone https://github.com/Prathammahajan0805/Axiom-chess-engine-cpp.git
cd Axiom-chess-engine-cpp
```

Build the engine:

```bash
make
```

Place the NNUE network at:

```text
src/nnue/net.bin
```

Run the executable:

```bash
./chess
```

On Windows:

```powershell
.\chess.exe
```

Then enter:

```text
uci
isready
position startpos
go movetime 2000
```

**Important:** Axiom automatically searches for `net.bin` relative to the executable's directory, at `src/nnue/net.bin`. Ensure the network file is present in that location.

---

## Building

The quickest way to build from the repository root on Linux, macOS, or MSYS2:

```bash
make
make test
```

### Requirements

- GCC (`g++`) or Clang with C++17 support.
- `std::thread` support.
- On Linux/macOS, link with `-pthread`.
- On Windows, use a compatible MinGW-w64/MSYS2 toolchain.
- Optionally, a UCI-compatible GUI such as Cute Chess or Arena.

### Source files to compile

The engine sources are located in `src/`.

Compile these engine translation units:

```text
attacks.cpp
bitboards.cpp
board.cpp
magic.cpp
main.cpp
makeMove.cpp
movegen.cpp
perft.cpp
zobrist.cpp
uci.cpp
search.cpp
evaluation.cpp
see.cpp
TT.cpp
benchmark.cpp
evaluation_nnue.cpp
```

Do **not** include `generateMagic_numbers.cpp` in the engine build. It is a standalone utility with its own `main()`.

### Linux / macOS

From the repository root:

```bash
g++ -O3 -std=c++17 -pthread -flto=auto -march=native -DNDEBUG \
src/attacks.cpp src/bitboards.cpp src/board.cpp src/magic.cpp \
src/main.cpp src/makeMove.cpp src/movegen.cpp src/perft.cpp \
src/zobrist.cpp src/uci.cpp src/search.cpp src/evaluation.cpp \
src/see.cpp src/TT.cpp src/benchmark.cpp src/evaluation_nnue.cpp \
-o chess
```

### Windows (PowerShell)

From the repository root:

```powershell
g++ -O3 -std=c++17 -pthread -flto=auto -march=native -DNDEBUG `
src/attacks.cpp src/bitboards.cpp src/board.cpp src/magic.cpp `
src/main.cpp src/makeMove.cpp src/movegen.cpp src/perft.cpp `
src/zobrist.cpp src/uci.cpp src/search.cpp src/evaluation.cpp `
src/see.cpp src/TT.cpp src/benchmark.cpp src/evaluation_nnue.cpp `
-o chess.exe
```

If `g++` is not recognised, install MinGW-w64 (for example through MSYS2) and add its `bin` directory to `PATH`.

### Build notes

- `assert()` guards undo-stack bounds and bit-scan helper inputs. `-DNDEBUG` disables these checks.
- `-march=native` optimises for the CPU compiling the engine; binaries built with it may not run on older or different processors.
- The engine uses GCC/Clang builtins, so MSVC is not supported without modifications.
- Attack tables, magic tables, Zobrist keys, evaluation tables, and the LMR table are initialised during startup.

---

## Using the engine (UCI)

UCI is a line-oriented protocol. The engine reads commands from standard input and writes responses to standard output.

### Supported commands

| Command | Behavior |
|---|---|
| `uci` | Prints engine identification and available options, then `uciok` |
| `isready` | Replies `readyok` |
| `ucinewgame` | Stops searches, resets the position, and clears the transposition table and history tables |
| `position startpos [moves ...]` | Sets the starting position and applies moves |
| `position fen <FEN> [moves ...]` | Loads a FEN and applies moves |
| `go ...` | Starts a search |
| `stop` | Stops the search and prints `bestmove` |
| `ponderhit` | Switches a pondering search to normal time control |
| `setoption name <Name> value <V>` | Configures engine options |
| `quit` | Stops any running search and exits |
| `bench [depth]` | Runs the perft-based benchmark |
| `go perft N` | Runs perft to depth N |

### Options

| Option | Type | Default | Effect |
|---|---|---|---|
| `Threads` | spin | 1 | Number of search threads |
| `Hash` | spin | 16 MB | Transposition-table allocation |
| `Move Overhead` | spin | 30 ms | Time reserved for GUI and OS overhead |
| `Ponder` | check | false | Enables pondering compatibility |
| `UseNNUE` | check | true | Enables NNUE evaluation |
| `EvalFile` | string | empty | Specifies a custom NNUE network file |

Option availability and defaults should be checked against the engine's current UCI output.

### Search limits

| Parameter | Meaning |
|---|---|
| `depth N` | Search to N plies |
| `movetime T` | Search for T milliseconds, accounting for move overhead |
| `wtime` / `btime` | Remaining clock time in milliseconds |
| `winc` / `binc` | Increment per move |
| `movestogo N` | Moves until the next time control |
| `infinite` | Search until `stop` |
| `nodes N` | Stop after the specified node count |
| `softnodes N` | Finish the current iteration after reaching the node threshold |
| `ponder` | Start a pondering search |
| `perft N` | Run perft to depth N |

`go mate` and `searchmoves` are not implemented. Unknown tokens are ignored.

### Move notation

Moves use coordinate notation:

```text
e2e4
g1f3
e7e8q
```

Castling is represented as a king move, for example `e1g1`.

### NNUE evaluation

Axiom uses a neural network-based evaluation system.

The NNUE architecture consists of:

- **Feature representation:** HalfKP.
- **Feature transformer:** 256 neurons per perspective.
- **Input:** Side-to-move and opponent accumulators.
- **Dense network:** 512 input features, 128 hidden neurons, and a scalar output.
- **Activation:** Clipped ReLU in the feature transformer, ReLU in the dense hidden layer.

The network is loaded automatically from `src/nnue/net.bin`, relative to the executable's directory. A custom network can also be selected through the `EvalFile` option.

A classical evaluation implementation is retained as a fallback.

---

## Connecting to a GUI

1. Build the engine and locate `chess.exe` or `chess`.
2. In your GUI's engine manager, add a new engine.
3. Select the executable and choose the UCI protocol.
4. Configure `Threads`, `Hash`, and other available options.
5. Ensure the NNUE network is available at the expected path.

[Cute Chess](https://cutechess.com/) is particularly useful for engine-versus-engine testing, tournaments, and rating estimation.

---

## Repository layout

```text
Axiom-chess-engine-cpp/
├── src/
│   ├── main.cpp
│   ├── uci.h / uci.cpp
│   ├── search.h / search.cpp
│   ├── evaluation.h / evaluation.cpp
│   ├── evaluation_nnue.hpp / evaluation_nnue.cpp
│   ├── movegen.h / movegen.cpp
│   ├── makeMove.h / makeMove.cpp
│   ├── board.hpp / board.cpp
│   ├── moves.h
│   ├── types.h
│   ├── bitboards.h / bitboards.cpp
│   ├── attacks.h / attacks.cpp
│   ├── magic.h / magic.cpp
│   ├── magic_nums.h
│   ├── zobrist.h / zobrist.cpp
│   ├── TT.h / TT.cpp
│   ├── see.h / see.cpp
│   ├── perft.h / perft.cpp
│   ├── benchmark.h / benchmark.cpp
│   ├── generateMagic_numbers.cpp
│   ├── nnue/
│   │   └── net.bin
│   └── training/
│       ├── train.cpp
│       ├── trainer.hpp
│       ├── calibrate.cpp
│       └── other training utilities
├── tests/
│   └── run_tests.py
├── mailbox/                 # Legacy mailbox prototype
├── Makefile
├── LICENSE
├── .gitignore
└── README.md
```

---

## Input handling

A FEN that cannot be played (invalid board shape, missing or multiple kings, pawns on back ranks, too many pieces, or the side that just moved left in check) is rejected with an `info string` message, and the previous position is kept.

Impossible castling rights and en-passant squares are ignored. Commands with unreadable numbers are reported and skipped, and `go depth` is capped at 64.

---

## Troubleshooting

**`g++` is not recognised.**  
Install a GCC toolchain and ensure its `bin` directory is on `PATH`.

**`make` is not found on Windows.**  
Use an MSYS2 shell or run the manual `g++` command in the Building section.

**The engine cannot load `net.bin`.**  
Check that the file exists at `src/nnue/net.bin` relative to the executable's directory. Also check that the network format is compatible with the engine.

**The GUI cannot communicate with the engine.**  
Launch the executable manually and type `uci`. You should see the engine identification, available options, and `uciok`.

**The engine ignores `Threads`.**  
Check that the GUI sends `setoption name Threads value N`.

---

## Author and license

Engine and code by **Pratham Mahajan**.

Released under the [GNU General Public License v3](LICENSE).

Contributions, bug reports, and reproducible test positions are welcome.
