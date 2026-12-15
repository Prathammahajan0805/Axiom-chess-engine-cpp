# Usage guide

How to build Axiom, run it, and talk to it over UCI.

- [Building](#building)
- [Running and the network file](#running-and-the-network-file)
- [UCI commands](#uci-commands)
- [Options](#options)
- [Search limits](#search-limits)
- [Output format](#output-format)
- [Command-line benchmark](#command-line-benchmark)
- [Connecting to a GUI](#connecting-to-a-gui)
- [Input handling](#input-handling)
- [Troubleshooting](#troubleshooting)

## Building

### Requirements

- GCC (`g++`) or Clang with C++17 support, tested with GCC 13 and Clang 18 (both give identical benchmark node counts). The engine uses GCC and Clang builtins, so MSVC is not supported.
- `make`. On Windows, use an MSYS2 shell with the MinGW-w64 toolchain.
- Python 3, only for `make test`.

### Make targets

| Command | Result |
|---|---|
| `make` | Builds `Axiom-nnue-1-v2.0.0` (with `.exe` on Windows) using `-O3`, LTO and `-march=native` |
| `make test` | Builds if needed, then runs `tests/run_tests.py` against the binary |
| `make pgo` | Profile-guided build: instrumented build, training run with `bench`, then an optimized rebuild |
| `make clean` | Removes binaries and profile data |

Useful variables:

| Variable | Default | Effect |
|---|---|---|
| `EXE` | `Axiom-nnue-1-v2.0.0` | Output file name. Use a relative name, for example `make EXE=axiom` |
| `CXX` | `g++` | Compiler. `make CXX=clang++` also works |
| `CXXFLAGS` | `-O3 -std=c++17 -Wall -Wextra -DNDEBUG -flto=auto` | Compiler flags |
| `ARCH` | `native` | Target CPU, see below |

### Choosing `ARCH`

The NNUE kernel is selected at compile time from the target instruction set.

| `ARCH` | Flags | NNUE kernel |
|---|---|---|
| `native` (default) | `-march=native` | AVX2 plus VNNI if the CPU has AVX-VNNI or AVX512-VNNI, otherwise AVX2, otherwise scalar |
| `x86-64-avx2` | `-march=x86-64-v3` | AVX2 |
| `x86-64-modern` | `-march=x86-64-v2 -mpopcnt` | Scalar |
| `arm64` | `-mcpu=apple-m1` | Scalar |
| anything else | no architecture flags | Scalar |

All kernels produce identical search results. A binary built with `-march=native` may not run on a different CPU, so use `ARCH=x86-64-avx2` for binaries you want to share.

### Building without make

The Makefile compiles every `src/*.cpp` except `generateMagic_numbers.cpp`, which is a standalone utility with its own `main()`.

```bash
g++ -O3 -std=c++17 -pthread -flto=auto -march=native -DNDEBUG \
    $(ls src/*.cpp | grep -v generateMagic_numbers.cpp) -o axiom
```

```powershell
$src = Get-ChildItem src\*.cpp | Where-Object { $_.Name -ne 'generateMagic_numbers.cpp' } | ForEach-Object { $_.FullName }
g++ -O3 -std=c++17 -pthread -flto=auto -march=native -DNDEBUG $src -o axiom.exe
```

### Build notes

- `-DNDEBUG` disables `assert()` checks on the undo stack and bit-scan helpers. Remove it to debug.
- Attack tables, magic tables, Zobrist keys, evaluation tables and the late-move-reduction table are initialized at startup.
- Training tools in `src/training/` are not part of the engine build. See [`nnue.md`](nnue.md#building-the-tools).

## Running and the network file

Start the binary and type UCI commands, or let a GUI do it.

At startup the engine looks for `net.bin` in this order and loads the first one it finds:

1. Next to the executable.
2. In the current working directory.
3. In `src/nnue/` below the executable's directory (this is where the repository keeps it, so a binary built in the repository root works as is).

The `uci` command reports the result, for example `info string evaluation: NNUE`. If no network is found or it fails validation, Axiom prints why and falls back to its classical evaluation. A network from elsewhere can be loaded with the `EvalFile` option.

## UCI commands

| Command | Behavior |
|---|---|
| `uci` | Prints identification, options, network status, then `uciok` |
| `isready` | Replies `readyok` |
| `ucinewgame` | Stops any search, resets the position, clears the transposition table and all history tables |
| `position startpos [moves ...]` | Sets the start position and plays the moves |
| `position fen <FEN> [moves ...]` | Loads a FEN and plays the moves |
| `go ...` | Starts a search, see [Search limits](#search-limits) |
| `stop` | Stops the search and prints `bestmove` |
| `ponderhit` | Turns a pondering search into a normal timed search |
| `setoption name <Name> value <V>` | Sets an option, names are case-insensitive |
| `bench [depth]` | Perft speed test from the current position, default depth 7 |
| `quit` | Stops any search and exits |

Unknown commands and tokens are ignored. Moves use coordinate notation (`e2e4`, `e7e8q`), and castling is a king move such as `e1g1`.

## Options

| Option | Type | Default | Range | Effect |
|---|---|---|---|---|
| `Threads` | spin | 1 | 1 to 256 | Search threads (Lazy SMP). Keep it at or below your core count |
| `Hash` | spin | 16 | 1 to 4096 | Transposition table size in MB, rounded down to a power-of-two number of 64-byte clusters |
| `Move Overhead` | spin | 30 | 0 to 5000 | Milliseconds reserved per move for the GUI, pipes and OS. `MoveOverhead` is accepted as an alias |
| `Ponder` | check | false | | Accepted for GUI compatibility. Pondering itself is driven by `go ponder` and `ponderhit` |
| `UseNNUE` | check | true | | Use the neural evaluation when a network is loaded |
| `EvalFile` | string | empty | | Path to an `AXNN` network file, spaces allowed |

Changing `Threads` or `Hash` stops the current search. `Threads` resets the history tables, and `Hash` reallocates and clears the transposition table.

## Search limits

| Parameter | Meaning |
|---|---|
| `depth N` | Search to N plies, capped at 64 |
| `movetime T` | Search for T milliseconds minus a safety margin of up to `Move Overhead` |
| `wtime` `btime` | Remaining clock time in milliseconds |
| `winc` `binc` | Increment per move |
| `movestogo N` | Moves until the next time control |
| `nodes N` | Hard node limit. Exact with one thread, checked every 2048 nodes with more |
| `softnodes N` | Finish the iteration that reaches N nodes, then stop |
| `infinite` | Search until `stop` |
| `ponder` | Search on the opponent's time until `ponderhit` or `stop` |
| `perft N` | Count leaf nodes to depth N and print a per-move divide |

`go mate` and `searchmoves` are not implemented and are ignored. How the clock parameters become a time budget is described in [Time management](architecture.md#time-management).

## Output format

During a search, thread 0 prints one line per completed depth:

```text
info depth 10 score cp 41 nodes 61968 nps 1169207 hashfull 40 time 53 pv g1f3 b8c6
```

Scores are `cp N` or `mate N`. The final line is `bestmove <move>`, followed by `ponder <move>` when the principal variation provides a legal reply.

## Command-line benchmark

Running the binary with `bench` as its first argument runs a fixed single-threaded search over eight positions and exits:

```bash
./Axiom-nnue-1-v2.0.0 bench        # default depth 11
./Axiom-nnue-1-v2.0.0 bench 9
```

It prints the total node count and nodes per second. The node count is deterministic for a given source tree and network, which makes it a quick regression signature. `make pgo` uses this mode as its training run. This is different from the UCI `bench` command above, which measures move generation only.

## Connecting to a GUI

1. Build the engine.
2. In the GUI's engine manager, add a new engine and select the executable.
3. Choose the UCI protocol.
4. Set `Threads`, `Hash` and `Move Overhead` to suit your machine.
5. Confirm the network loaded by running `uci` by hand once and looking for `evaluation: NNUE`.

[Cute Chess](https://cutechess.com/) is well suited to engine-versus-engine testing, tournaments and rating estimation.

## Input handling

A FEN that cannot be played (invalid board shape, missing or multiple kings, pawns on the back ranks, too many pieces, or the side that just moved left in check) is rejected with an `info string` message and the previous position is kept. Impossible castling rights and en passant squares are ignored. Commands with unreadable numbers are reported and skipped. These cases are covered by `make test`.

## Troubleshooting

**`g++` is not recognized.**
Install a GCC toolchain (on Windows, MSYS2 with MinGW-w64) and put its `bin` directory on `PATH`.

**`make` is not found on Windows.**
Use an MSYS2 shell, or run the manual `g++` command from [Building without make](#building-without-make).

**The engine says "Hand-written evaluation in use".**
No network was found or the file was rejected. Check that `src/nnue/net.bin` exists below the executable's directory, or point `EvalFile` at a valid `AXNN` file. The message printed by `uci` names the exact problem.

**The GUI cannot talk to the engine.**
Launch the executable by hand and type `uci`. You should see the identification, the options and `uciok`.

**The engine ignores `Threads`.**
Check that the GUI sends `setoption name Threads value N` before the search starts.

**Games are lost on time.**
Raise `Move Overhead` to at least the real delay between `go` and the GUI receiving `bestmove`. See [Known limitations](testing.md#known-limitations).
