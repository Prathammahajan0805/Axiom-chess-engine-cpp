# AXIOM C++ Chess Engine

A **UCI-compatible chess engine written in C++17**, built around a bitboard board representation, magic-bitboard sliding-piece attacks, fully legal move generation, a modern alpha-beta search (PVS with a long list of pruning and reduction heuristics), a tapered hand-crafted evaluation, a clustered, lockless transposition table, Lazy-SMP-style multithreading, and tournament-style time management.

The engine speaks the [Universal Chess Interface](https://www.shredderchess.com/download/div/uci.zip) over standard input/output, so it plugs straight into GUIs and match runners such as Cute Chess or Arena.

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
| **Board** | 12 piece bitboards + white/black/occupied bitboards, 64-square mailbox (`pieceOn`), FEN loading, piece-placement FEN export, incremental Zobrist and pawn hashes |
| **Move generation** | Fully **legal** generation (no pseudo-legal filtering): checker/pin detection, check masks, pin rays, en-passant discovered-check test, castling rules, all four promotion pieces; generation modes `ALL`, `CAPTURES`, `QUIET` (quiet) |
| **Sliding attacks** | Magic bitboards for rooks and bishops with precomputed magic numbers; `line[][]` and `between[][]` lookup tables |
| **Search** | Iterative deepening, aspiration windows, principal-variation search, quiescence search, triangular PV table, mate-distance pruning |
| **Pruning / reductions** | Null-move pruning, reverse futility, razoring, ProbCut, futility pruning, late-move pruning, SEE pruning, late-move reductions, internal iterative reduction |
| **Extensions** | Check extension, singular extension |
| **Move ordering** | TT move, SEE-aware capture scoring, killers, counter-moves, butterfly history, 1-ply continuation history, capture history |
| **Evaluation** | Tapered (mid/end game) PeSTO-style piece-square tables plus mobility, pawn structure (cached), king safety, rooks, threats, outposts, bishop pair, space, imbalance, and opposite-color-bishop scaling; pawn-hash-indexed **correction history** on the static eval |
| **Draw detection** | Repetition, 50-move rule, insufficient material |
| **Transposition table** | Lockless, XOR-verified 16-byte entries in 4-entry cache-line clusters, depth-and-age replacement, mate-score normalisation, resizable through the UCI `Hash` option (default 16 MB) |
| **Static exchange evaluation** | Iterative swap-list SEE with least-valuable-attacker and x-ray handling |
| **Time management** | Per-move budget from clocks, soft limit that can end a move early (best-move stability, score trend, node share), "easy move" exit, hard limit checked inside the search |
| **Parallel search** | Configurable thread count (`Threads`), per-thread state, shared transposition table |
| **Protocol** | UCI: `uci`, `isready`, `ucinewgame`, `position`, `go`, `setoption`, `stop`, `ponderhit`, `quit`, plus `bench` and `go perft` |
| **Tooling** | `Makefile`, automated release tests (`make test`), perft/divide (`go perft N`), a perft-based speed benchmark (`bench`), and a standalone magic-number generator |

---

## Quick start

```bash
git clone https://github.com/Prathammahajan0805/Axiom-chess-engine-cpp.git
cd Axiom-chess-engine-cpp
make
./Axiom-v1.0.0
```

Then type:

```
uci
isready
position startpos
go movetime 2000
```

The transposition table is allocated at start-up (16 MB). Use `setoption name Hash value <MB>` to change its size.

---

## Building

The quickest way, from the repository root (Linux, macOS or MSYS2):

```bash
make          # builds ./chess
make test     # perft counts and bad-input checks (needs Python 3)
```

### Requirements

- GCC (`g++`) or Clang with C++17 support. C++17 is required (the code uses structured bindings and `std::clamp`).
- `std::thread` support. On Linux/macOS pass `-pthread`. On Windows use a MinGW-w64/MSYS2 build with POSIX threads.
- Optionally, a UCI GUI such as [Cute Chess](https://cutechess.com/) or Arena.

### Source files to compile

All engine sources live in `bitboards/`. Compile these 15 translation units together:

```
attacks.cpp  bitboards.cpp  board.cpp  magic.cpp  main.cpp  makeMove.cpp  movegen.cpp  perft.cpp
zobrist.cpp  uci.cpp  search.cpp  evaluation.cpp  see.cpp  TT.cpp  benchmark.cpp
```

Do **not** add `generateMagic_numbers.cpp`: it is a separate tool with its own `main()` (see [Regenerating magic numbers](#regenerating-magic-numbers)).

### Linux / macOS

```bash
cd bitboards
g++ -O3 -std=c++17 -pthread -flto=auto -march=native -DNDEBUG attacks.cpp bitboards.cpp board.cpp magic.cpp main.cpp makeMove.cpp movegen.cpp perft.cpp zobrist.cpp uci.cpp search.cpp evaluation.cpp see.cpp TT.cpp benchmark.cpp -o chess
./chess
```

### Windows (PowerShell)

```powershell
cd path\to\Axiom-chess-engine-cpp\bitboards
g++ -O3 -std=c++17 -pthread -flto=auto -march=native -DNDEBUG attacks.cpp bitboards.cpp board.cpp magic.cpp main.cpp makeMove.cpp movegen.cpp perft.cpp zobrist.cpp uci.cpp search.cpp evaluation.cpp see.cpp TT.cpp benchmark.cpp -o chess.exe
.\chess.exe
```

If `g++` is not recognised, install MinGW-w64 (for example through MSYS2 or winlibs) and add its `bin` folder to `PATH`.

### Build notes

- `assert()` guards the undo-stack bounds in `makeMove`/`unMakeMove` and the input of the bit-scan helpers. `-DNDEBUG` compiles these checks out, so an overflow would then corrupt memory instead of stopping the program.
- `-march=native` is optional. The engine relies on `__builtin_popcountll`, `__builtin_ctzll` and `__builtin_bswap64`, which are GCC/Clang builtins, so MSVC is **not** supported without changes.
- Attack tables, magic tables, Zobrist keys, evaluation tables and the LMR table are built once, when the first `Board` is constructed.

---

## Using the engine (UCI)

UCI is a line-oriented text protocol: type one command per line. The engine reads from standard input and writes to standard output.

### Supported commands

| Command | Behavior |
|---|---|
| `uci` | Prints `id name Axiom 1.0`, `id author Pratham Mahajan`, the four options below, then `uciok` |
| `isready` | Replies `readyok` |
| `ucinewgame` | Stops any search, resets to the start position, clears the transposition table and the per-thread history tables |
| `position startpos [moves ...]` | Sets the start position, then applies the given moves |
| `position fen <FEN> [moves ...]` | Loads a FEN (the full-move number is ignored), then applies the given moves |
| `go ...` | Starts a search (see [Search limits](#search-limits)). The search runs on background threads, so the engine stays responsive to `stop` |
| `stop` | Stops the search; the engine prints `bestmove` |
| `ponderhit` | Switches a pondering search to normal time control |
| `setoption name <Name> value <V>` | Stops any search, then sets `Threads`, `Hash` or `Move Overhead` |
| `quit` | Stops any running search and exits. Closing standard input does the same |
| `bench [depth]` | Runs perft from the current position (default depth 7) and prints the divide, nodes per second and node count |

`position` and `go` also stop any search that is still running.

### Options

| Option | Type | Default | Range | Effect |
|---|---|---|---|---|
| `Threads` | spin | 1 | 1 to 256 | Number of search threads |
| `Hash` | spin | 16 | 1 to 4096 | Transposition-table size in MB (rounded down to a power-of-two number of 64-byte clusters). If the memory cannot be allocated, the old table is kept |
| `Move Overhead` | spin | 30 | 0 to 5000 | Milliseconds per move reserved for the GUI, pipes and OS. Set it at least as high as the latency you measure between `go` and the GUI receiving `bestmove`; see [Time management](#time-management) |
| `Ponder` | check | false | n/a | Declared for GUI compatibility; see [Pondering](#pondering) |

Option names may contain spaces (`Move Overhead`) and are matched case-insensitively, as the UCI specification requires (`setoption name hash value 64` works); `MoveOverhead` is accepted as an alias for command lines that cannot quote a space.

### Search limits

`go` accepts these parameters:

| Parameter | Meaning |
|---|---|
| `depth N` | Search to N plies. With no clock given, there is no time limit |
| `movetime T` | Search for T milliseconds, less `Move Overhead` (at most half of T is held back), so the move arrives inside T. Ends sooner only if depth 64 is reached |
| `wtime` / `btime` | Remaining clock time (ms) for White / Black |
| `winc` / `binc` | Increment per move (ms) |
| `movestogo N` | Moves until the next time control (default assumption: 30) |
| `infinite` | Search until `stop`. Depth is capped at 64, and `bestmove` is held back until `stop` |
| `nodes N` | Stop after N nodes. With `Threads 1` the limit is exact and the search is fully reproducible (same position, same result); with more threads the total is checked every 2048 nodes. The best move of the last completed depth is played; if not even depth 1 finished, a legal move is still returned |
| `softnodes N` | Extension: finish the depth in progress once N nodes have been reached, then stop. Used for self-play data generation |
| `ponder` | Start a pondering search (see [Pondering](#pondering)) |
| `perft N` | Print the perft divide for depth N (1 or more). No search is started and no `bestmove` is sent |

`go mate` and `searchmoves` are **not** implemented; unknown tokens are ignored.

Priority order when several are given: `perft` > `infinite` > `movetime` > `depth` (without clocks) > clocks (a `depth` given alongside clocks acts as an extra depth cap).

### Move notation

Moves use coordinate notation: `e2e4`, `g1f3`, `e7e8q` (promotion piece is a lower-case letter). Castling is a king move (`e1g1`, `e1c1`, `e8g8`, `e8c8`). Illegal or malformed moves in a `position ... moves` list stop the move list at that point.

### Example session

```
> uci
id name Axiom 1.0
id author Pratham Mahajan
option name Threads type spin default 1 min 1 max 256
option name Hash type spin default 16 min 1 max 4096
option name Move Overhead type spin default 30 min 0 max 5000
option name Ponder type check default false
uciok
> setoption name Hash value 64
> isready
readyok
> position startpos moves e2e4 e7e5
> go movetime 1000
info depth 1 score cp ... nodes ... nps ... time ... pv ...
...
bestmove g1f3
> quit
```

Depth, score and move depend on the hardware and time given.

### Search output

At the end of each completed iteration, thread 0 prints one `info` line:

```
info depth <d> score <cp <n> | mate <n>> nodes <n> nps <n> hashfull <permille> time <ms> pv <moves...>
```

`nodes` and `nps` are totals over all search threads (other threads publish their counts every 2048 nodes, so the figure can trail by a few thousand nodes). `hashfull` is sampled from the transposition table and counts only entries written by the current search. Every line is built as one string and written under a lock, so output from different threads never interleaves.

Mate scores are reported as `mate N` (in moves), centipawn scores as `cp N`. The final line is `bestmove <move> [ponder <move>]`, where the ponder move is the second move of the principal variation. It is left out when there is no legal second move belonging to the chosen best move.

---

## Connecting to a GUI

1. Build the engine and note the path to the executable (`chess.exe` / `chess`).
2. In your GUI's engine manager, add a new engine, choose that executable, and select the **UCI** protocol.
3. Optionally set `Hash` (for example 64 or 128) and `Threads` in the engine options.
4. Start a game or analysis session.

[Cute Chess](https://cutechess.com/) is particularly handy for engine-versus-engine testing.

---

## Repository layout

```
Axiom-chess-engine-cpp/
├── bitboards/                  ← the engine (everything you need to build and run)
│   ├── main.cpp                program entry point → initUCI()
│   ├── uci.h / uci.cpp         UCI parser, option handling, search launch, time budget
│   ├── search.h / search.cpp   alpha-beta search, quiescence, time management, thread loop
│   ├── evaluation.h / .cpp     tapered evaluation, pawn hash table, all eval terms
│   ├── movegen.h / .cpp        legal move generation, check/pin detection, attack queries
│   ├── makeMove.h / .cpp       make/unmake (incl. null move), pin helper
│   ├── board.hpp / board.cpp   Board class, FEN loading, one-time initialization
│   ├── moves.h                 32-bit Move encoding and accessors
│   ├── types.h                 enums (Piece, Color, Castling, GenType, TTFlag), Undo struct
│   ├── bitboards.h / .cpp      Bitboard type, Square/File/Rank, bit helpers, printing
│   ├── attacks.h / .cpp        leaper tables, slider tables, line/between, pawn masks
│   ├── magic.h / .cpp          magic index function
│   ├── magic_nums.h            precomputed rook and bishop magic numbers
│   ├── zobrist.h / .cpp        Zobrist keys (xorshift64)
│   ├── TT.h / TT.cpp           transposition table
│   ├── see.h / see.cpp         static exchange evaluation
│   ├── perft.h / perft.cpp     perft and perft-divide
│   ├── benchmark.h / .cpp      perft-based speed benchmark (the `bench` command)
│   └── generateMagic_numbers.cpp   standalone tool that generated magic_nums.h
├── tests/run_tests.py          perft counts and bad-input checks
├── mailbox/                    legacy mailbox prototype (not part of the engine)
├── Makefile                    build, test and clean targets
├── LICENSE                     GNU General Public License v3
├── .gitignore
└── README.md
```

---
## Input handling

A FEN that cannot be played (wrong board shape, not one king per side, pawns on the back ranks, too many pieces, or the side that just moved left in check) is rejected with an `info string` message and the previous position is kept. Impossible castling rights and en-passant squares are ignored. Commands with unreadable numbers are reported and skipped, and `go depth` is capped at 64.

---

## Troubleshooting

**`g++` is not recognised.** Install a GCC toolchain (MinGW-w64/MSYS2/winlibs on Windows, `build-essential` on Debian/Ubuntu, Xcode command-line tools on macOS) and make sure its `bin` directory is on `PATH`. Verify with `g++ --version`.

**`make` is not found on Windows.** Use an MSYS2 shell, or run the `g++` command in [Building](#building). Some MinGW installs name it `mingw32-make`.

**Undefined reference to `bench`.** Add `benchmark.cpp` to the build.

**Undefined reference to `pthread_create` / `std::thread` errors.** Add `-pthread`, or use a MinGW-w64 toolchain with POSIX threads on Windows.

**`multiple definition of main`.** You included `generateMagic_numbers.cpp` in the engine build. Compile only the 15 files listed in [Building](#source-files-to-compile).

**A scripted search ends too early.** `quit` and end of input stop the search immediately. Wait for `bestmove` before sending them.

**The GUI cannot talk to the engine.** Launch the executable by hand and type `uci`; you should see the option list and `uciok`.

**The engine ignores `Threads`.** Confirm the GUI sends `setoption name Threads value N`; the option name is case-insensitive.

---

## Author and license

Engine and code by **Pratham Mahajan**.

Released under the [GNU General Public License v3](LICENSE).

Contributions, bug reports and reproducible test positions are welcome.