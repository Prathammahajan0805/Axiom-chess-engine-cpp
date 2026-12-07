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
7. [Architecture and internals](#architecture-and-internals)
   - [Board representation](#board-representation)
   - [Move encoding](#move-encoding)
   - [Attack generation and magic bitboards](#attack-generation-and-magic-bitboards)
   - [Move generation](#move-generation)
   - [Making and unmaking moves](#making-and-unmaking-moves)
   - [Zobrist hashing](#zobrist-hashing)
   - [Transposition table](#transposition-table)
   - [Static exchange evaluation (SEE)](#static-exchange-evaluation-see)
   - [Search](#search)
   - [Move ordering and history heuristics](#move-ordering-and-history-heuristics)
   - [Time management](#time-management)
   - [Multithreading](#multithreading)
   - [Pondering](#pondering)
   - [Evaluation](#evaluation)
8. [Testing and benchmarking](#testing-and-benchmarking)
9. [Regenerating magic numbers](#regenerating-magic-numbers)
10. [Legacy prototype (`mailbox/`)](#legacy-prototype-mailbox)
11. [Known limitations](#known-limitations)
12. [Input handling](#input-handling)
13. [Troubleshooting](#troubleshooting)
14. [Author and license](#author-and-license)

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
| **Evaluation** | Tapered (mid/end game) PeSTO-style piece-square tables plus mobility, pawn structure (cached), king safety, rooks, threats, outposts, bishop pair, space, imbalance, and opposite-colour-bishop scaling; pawn-hash-indexed **correction history** on the static eval |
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
./chess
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
g++ -O3 -std=c++17 -pthread attacks.cpp bitboards.cpp board.cpp magic.cpp main.cpp makeMove.cpp movegen.cpp perft.cpp zobrist.cpp uci.cpp search.cpp evaluation.cpp see.cpp TT.cpp benchmark.cpp -o chess
./chess
```

### Windows (PowerShell)

```powershell
cd path\to\Axiom-chess-engine-cpp\bitboards
g++ -O3 -std=c++17 -pthread attacks.cpp bitboards.cpp board.cpp magic.cpp main.cpp makeMove.cpp movegen.cpp perft.cpp zobrist.cpp uci.cpp search.cpp evaluation.cpp see.cpp TT.cpp benchmark.cpp -o chess.exe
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

| Command | Behaviour |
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
| `ponder` | Start a pondering search (see [Pondering](#pondering)) |
| `perft N` | Print the perft divide for depth N (1 or more). No search is started and no `bestmove` is sent |

`go nodes`, `go mate`, and `searchmoves` are **not** implemented; unknown tokens are ignored.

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
│   ├── board.hpp / board.cpp   Board class, FEN loading, one-time initialisation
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

## Architecture and internals

```mermaid
flowchart LR
    GUI[Chess GUI / UCI client] -->|stdin| UCI[uci.cpp<br/>command loop]
    UCI -->|position| BOARD[Board<br/>bitboards + hashes]
    UCI -->|go| BUDGET[time budget]
    BUDGET --> THREADS[search threads<br/>threadLoop]
    THREADS --> SEARCH[search / quiescence]
    SEARCH --> MOVEGEN[movegen<br/>legal moves]
    SEARCH --> EVAL[evaluation<br/>+ pawn hash]
    SEARCH --> TT[(transposition<br/>table)]
    SEARCH --> SEE[SEE]
    MOVEGEN --> ATTACKS[attacks<br/>magic bitboards]
    THREADS -->|info / bestmove| GUI
```

### Board representation

Defined in `board.hpp`. Squares are numbered **A1 = 0 … H8 = 63** (little-endian rank-file mapping: `square = rank * 8 + file`).

| Member | Meaning |
|---|---|
| `Bitboard pieces[12]` | One bitboard per piece: `WP, WN, WB, WR, WQ, WK, BP, BN, BB, BR, BQ, BK` |
| `whitePieces`, `blackPieces`, `occupied` | Aggregate occupancy, refreshed by `updateOccupancies()` |
| `std::array<Piece,64> pieceOn` | Mailbox for O(1) "what is on this square" |
| `sideToMove`, `castlingRights`, `enPassantSquare`, `halfMoveClock` | Standard state. Castling rights are bit flags: `WHITE_KINGSIDE=1`, `WHITE_QUEENSIDE=2`, `BLACK_KINGSIDE=4`, `BLACK_QUEENSIDE=8` |
| `whiteKingSquare`, `blackKingSquare` | Cached king squares |
| `hash`, `pawnHash` | Incrementally updated Zobrist hashes (full position / pawns only) |
| `ply`, `history[512]`, `moveHistory[512]`, `hashHistory[1024]` | Undo stack used by unmake and repetition detection |

`loadFEN()` reads piece placement, side to move, castling rights, en-passant square and half-move clock, and computes both hashes. The full-move number is ignored. `toFEN()` serialises the **piece-placement field only**. The `Board` is a plain value type (≈31 KB) and is deep-copied for each search thread.

### Move encoding

Moves are packed into a single `uint32_t` (`moves.h`):

| Bits | Field |
|---|---|
| 0-5 | from square |
| 6-11 | to square |
| 12-15 | moved piece |
| 16-19 | captured piece |
| 20-23 | promotion piece |
| 24 | is capture |
| 25 | is double pawn push |
| 26 | is en passant |
| 27 | is castling |

Accessors (`getFrom`, `getTo`, `getMovedPiece`, `isCapture`, `isEnPassant`, `isCastle`, …) are inline mask-and-shift helpers. `Move{0}` is the "null/no move" sentinel and prints as `0000` in UCI.

### Attack generation and magic bitboards

`attacks.cpp` builds, once at start-up:

- **Leaper tables:** `pawnAttacks[2][64]`, `knightAttacks[64]`, `kingAttacks[64]`.
- **Slider tables:** `rookAttacks[64][4096]` and `bishopAttacks[64][512]`, indexed by magic hashing:
  `index = ((occupancy & mask) * magic) >> (64 - bits)`.
  The relevant-occupancy masks exclude board edges. Tables are populated by enumerating every blocker subset and computing the true attack set with simple ray walks (`rookAttacksOnTheFly`, `bishopAttacksOnTheFly`).
- **Geometry tables:** `line[64][64]` (the full line through two aligned squares) and `between[64][64]` (squares strictly between them). These power pin and check-block logic.
- **Pawn-structure masks:** north/south fill "splats", white/black passed-pawn masks, file masks and adjacent-file masks, used by the evaluation.

Queries are single table lookups: `getRookAttacks(sq, occ)` and `getBishopAttacks(sq, occ)` (queens combine both).

### Move generation

`movegen.cpp` generates **strictly legal** moves, so the search never has to make-then-test.

1. **Checkers and pins** (`generateCheckersAndPins`): finds all pieces giving check to the side-to-move's king, builds a `checkMask` (all squares if not in check; the checker plus the ray between if single check; empty if double check), and computes the `pinned` set with a `pinRay[sq]` for each pinned piece.
2. **Double check:** only king moves are generated.
3. **Piece generators** are templated on `GenType` (`ALL`, `CAPTURES`, `QUIET`) so quiescence search can ask for captures only. Castling and non-capture promotions belong to the quiet group.
   - *Pawns:* single/double pushes, captures, en passant, and promotions to knight, bishop, rook and queen (including capture-promotions). En passant additionally tests whether removing both pawns exposes the king to a rook/bishop/queen along a rank or diagonal.
   - *Knights / sliders:* masked by `checkMask` and restricted to the pin ray when pinned (a pinned knight cannot move).
   - *King:* destination squares are tested with `isSquareAttacked` using an occupancy that has the king removed from its origin (so the king cannot "hide" behind itself on a slider's ray). Castling checks rights, empty squares between king and rook, that the king is not in check, and that the squares it crosses/lands on are not attacked.
4. Moves are stored in a fixed `MoveList` (`Move moves[256]`).

Helpers: `isSquareAttacked`, `isInCheck`, `hasNonePawnPieces` (used to avoid null-move in pawn-only endgames, i.e. zugzwang protection).

### Making and unmaking moves

`makeMove` / `unMakeMove` (`makeMove.cpp`) update everything incrementally: piece bitboards, aggregate occupancies, mailbox, king squares, castling rights (king moves, rook moves, and rook captures on corner squares), en-passant square, half-move clock, and both Zobrist hashes. State needed to revert (en-passant square, king squares, castling rights, half-move clock, hashes) is pushed to the `history` stack; unmake restores it directly rather than recomputing.

`makeNullMove` / `unmakeNullMove` flip the side to move (clearing en passant) for null-move pruning.

### Zobrist hashing

`zobrist.cpp` generates 64-bit keys with a fixed-seed xorshift64 generator, so hashes are reproducible across runs: `randomForZobrist[12][64]` for pieces, `randomForCastling[16]` for each castling-rights combination, `randomForEnPassant[8]` per file, and `randomForSide`. A separate **pawn hash** (pieces `WP`/`BP` only) is maintained for the pawn-structure cache and the correction history.

### Transposition table

`TT.h` / `TT.cpp` implement a table shared by all search threads without locks.

**Layout**

- The table is an array of **clusters** of `CLUSTER_SIZE = 4` entries, aligned to 64 bytes (one cache line on common hardware). A position maps to one cluster with `hash & (clusterCount - 1)`.
- Each `TTEntry` is 16 bytes: two `std::atomic<uint64_t>` words, `data` and `check = key ^ data`.
- At the default 16 MB this gives 262,144 clusters (1,048,576 entries).

| `data` bits | Field |
|---|---|
| 0-27 | best move |
| 28-43 | score (signed 16-bit) |
| 44-51 | depth (clamped to 0-255) |
| 52-53 | bound flag + 1 (`EXACT`, `LOWERBOUND`, `UPPERBOUND`) |
| 54-61 | generation |

An empty slot has `data == 0`.

**Concurrency**

- All loads and stores are relaxed atomics, so concurrent access is not a data race in C++ terms.
- `probe()` reads both words once and accepts the entry only if `check ^ data` equals the position's key. If the two words come from different writes, this test will almost always fail and the entry is ignored.
- Writers do not coordinate. Two threads can overwrite each other's result or store the same position twice, which loses some information but is acceptable for a cache.
- `clearTT()` and `resizeTT()` must only run while no search is active. The UCI layer stops the search first.

**Replacement**

1. If the position is already in the cluster and the stored depth is greater than the new one, the stored result is kept and its generation refreshed. Otherwise it is overwritten.
2. A new position takes an empty slot if there is one.
3. Otherwise it replaces the slot with the lowest `depth - 8 * age`, where age is the number of searches since that entry was written or refreshed.

`newTTSearch()` advances the generation (8-bit, wraps around) at the start of every `go`. The table is kept between moves and cleared on `ucinewgame` and on resize.

**Mate scores** are converted on store and probe (`scoreToTT` / `scoreFromTT`) so they stay correct at different plies.

### Static exchange evaluation (SEE)

`see.cpp` evaluates a capture sequence on one square without making moves. It uses the iterative "swap list" algorithm: repeatedly add the least valuable attacker for the side to move, update the occupancy (which uncovers x-ray sliders behind captured/moving pieces), and at the end negamax the gain list backwards. Handles en-passant removal and avoids capturing with the king into a defended square. A quiet move starts with a gain of zero. Promotions are counted: a promoting move gains (new piece − pawn), and the promoted piece is what the opponent then captures. The swap list is resolved exactly (no sign-only early exit), so the returned value is the true exchange value, and `seeGE` agrees with it for every threshold.

Values: pawn 100, knight 320, bishop 330, rook 500, queen 900, king 0 (`SEE_VALUE[]`). `seeGE(board, move, threshold)` is the convenience predicate used throughout the search.

### Search

Implemented in `search.cpp`. Scores are in centipawns from the side to move's perspective; `MATE_SCORE = 30000`, `INF = 32000`, maximum search ply `MAX_PLY = 128`.

**Framework**

- **Iterative deepening** with **aspiration windows**: starts at ±25 cp around the previous score and doubles the failing side's window on a fail-low/fail-high.
- **Principal-variation search (PVS):** first move with a full window, the rest with a null window and re-search if they beat alpha.
- **Quiescence search:** probes and stores the **transposition table** (depth-0 entries; any entry may cut off in null-window nodes, never in PV nodes; the TT capture is searched first); stand-pat is taken first (the static eval is not computed when in check), captures only, including capture-promotions (all legal moves when in check), delta-style pruning (`standPat + captureValue + 200 < alpha`), and skipping captures with negative SEE. Non-capture promotions are not searched here.
- **Triangular PV table** for reporting the principal variation.
- **Mate-distance pruning** to tighten the window around known mate distances.
- **TT cutoffs** for `EXACT` / bound entries with sufficient depth (never at the root).

**Draw detection**

- *Repetition:* a position that repeats **inside the search tree** is a draw at its first repetition; a position that already occurred **before the root** (in the game history) needs a third occurrence, matching the real rule. Only the positions since the last capture or pawn move are compared.
- *Fifty-move rule:* half-move clock ≥ 100.
- *Insufficient material:* K vs K, K+minor vs K, and K+B vs K+B with same-coloured bishops. This is not applied at the root, so the engine still returns a move.

**Pruning, reductions and extensions** (conditions are listed per technique; reverse futility and null-move pruning also run in PV nodes below the root)

| Technique | Conditions and parameters |
|---|---|
| **Check extension** | +1 ply when in check |
| **Singular extension** | depth ≥ 8, TT entry with depth ≥ depth−3, non-upper-bound, non-mate score. Searches the node without the TT move at depth `(depth−1)/2` with `sBeta = ttScore − 2*depth`. If that fails low, the TT move is extended by one ply; if `sBeta ≥ beta`, the node returns `sBeta`. The excluded search neither takes TT cutoffs nor stores to the table |
| **Internal iterative reduction** | depth ≥ 4, no TT entry, not in check → depth − 1 |
| **ProbCut** | depth ≥ 5, non-PV, not in check; tries captures that pass SEE against `beta + 150` with a depth − 4 search |
| **Reverse futility pruning** | depth ≤ 6; margin `120*depth`, +30 if not improving |
| **Razoring** | non-PV, depth ≤ 3, `staticEval + 120*depth < alpha`, confirmed by quiescence |
| **Null-move pruning** | depth ≥ 3, not in check, side has non-pawn material; reduction `R = 2 + depth/6` |
| **Late-move pruning** | non-PV quiet moves, depth ≤ 8, after `3 + 2*depth² (+depth if improving)` quiets |
| **Futility pruning** | non-PV quiet moves, depth ≤ 8; margin `100 + 90*depth (+30 if not improving) + clamp(history/64, 0, 200)` |
| **SEE pruning** | non-PV, depth ≤ 8: skips moves failing `-20*depth²` (captures) / `-50*depth` (quiets), −30 more if not improving |
| **Late-move reductions** | depth ≥ 3, move index ≥ 3, quiet, not in check and not giving check. Base from table `0.75 + ln(depth)·ln(moveIndex)/2.25`, minus `history/8192`, plus 1 if not improving; re-searched at full depth if it beats alpha |
| **"Improving" heuristic** | static eval compared with the eval two plies earlier; tightens/loosens pruning margins |

Moves exempt from quiet pruning: the TT move, killers, the counter-move, moves with strong history (> 4000), and **moves that give check** (decided without making the move by `givesCheck()`: direct, discovered, en-passant, promotion and castling-rook checks). Exempting checks is what lets the engine see quiet mates such as a queen sacrifice followed by a back-rank mate at shallow depth.

**Static-eval correction history.** A table indexed by side to move and the low bits of the pawn hash (`2 × 16384` entries) learns the average error between the static eval and the search result, and adds it back (`eval + corr/256`) to the static evaluation used for pruning decisions. It is updated at the end of non-check nodes, but only when the search result is a trustworthy sample of the static-eval error: not when the result is a fail-low bound whose best move is a capture or promotion, and not when the position is a mate score. This keeps tactical noise out of the table. Pawn captures update the pawn hash, so they select a different entry.

### Move ordering and history heuristics

Moves are scored once per node and picked by selection sort (best remaining first):

| Component | Score |
|---|---|
| TT move | 100000 |
| Captures | `(victim - attacker + 5) * 1000` (MVV-LVA flavour) + `captureHistory/4`, then **+20000** if SEE ≥ 0 or **−30000** if SEE < 0 (bad captures sort last) |
| Promotions | +10000 |
| Killer moves (2 per ply) | +6000 / +5000 |
| Counter-move (reply to the previous move) | +4000 |
| Continuation history | `contHistory[prevPiece][prevTo][piece][to]` |
| Butterfly history | `historyHeuristic[color][from][to]` |

On a beta cutoff, the cutting quiet move gets a history bonus of `depth²` (using the gravity formula `h += bonus - h*|bonus|/16000`, clamped to ±16000), earlier quiets that failed to cut get a matching malus, captures update `captureHistory`, and killers/counter-moves are refreshed.

### Time management

Budget (`uci.cpp`, `computeSearchBudget`), for clock-based `go`:

```
mtg      = movestogo (default 30, capped at 50)
pool     = remaining + increment × (mtg − 1) − MoveOverhead × (mtg + 2)     (at least 1 ms)
optimal  = pool / mtg                                                       (at least 1 ms)
hard     = min(3 × optimal, (remaining − MoveOverhead) / 2)                 (at least 1 ms)
```

`optimal` is the base for the soft limit and `hard` is the point where the search is aborted. The overhead is charged for every move still to be played, not once, so when the increment cannot pay for it the pool shrinks and the engine plays faster instead of draining the clock toward zero. The last `Move Overhead` ms are never spent, and a single move never takes more than half of what is left.

`Move Overhead` (default 30 ms) is the per-move time the GUI, pipes and OS need on top of the search. If games are lost on time, measure the real delay between `go` and the GUI receiving `bestmove` and set the option at least that high; a delay larger than the overhead is paid out of the clock on every move.

`movetime T` searches for `T − min(Move Overhead, T/2)` ms with no soft limit or easy-move exit. `depth` alone and `infinite` search without a clock.

For clock-based searches, after every completed iteration thread 0 recomputes a **soft limit** (`computeSoftLimit`) as `optimal` multiplied by:

- a **stability factor** (1.5 → 0.75) depending on how many iterations in a row the best move has stayed the same,
- a **score-trend factor** (higher when the score drops, slightly higher when it jumps up),
- a **node-share factor** (lower when the best move consumed most of the iteration's nodes),

clamped between 40% of `optimal` and the hard limit, so a move can run past `optimal` (up to 3×) when the position is unstable. The search also stops early on an **"easy move"** (depth ≥ 6, best move stable for ≥ 4 iterations, best move ahead of the second-best by > 50 cp, and ≥ 50% of `optimal` used). The hard limit is polled inside the search every 2048 nodes by thread 0.

### Multithreading

`Threads` (clamped to 1-256) starts that many search threads in a **Lazy-SMP style**: each thread owns a deep copy of the board and its own killers, history tables, continuation/capture/correction history, counter-moves, PV table and pawn hash table, and all threads run the same iterative-deepening loop while **sharing the transposition table**, which is how they help each other. There is no explicit work splitting. The table is lockless (see [Transposition table](#transposition-table)). Set `Threads` no higher than the number of CPU cores.

What carries over between moves depends on the table:

| State | Lifetime |
| --- | --- |
| Transposition table | Kept between moves; cleared on `ucinewgame` and on a `Hash` change |
| Butterfly, continuation and capture history, counter-moves, pawn correction history | Kept between moves within a game; cleared on `ucinewgame` and when `Threads` changes |
| Killers, PV table, move stack, node counters, time-management state | Reset at the start of every `go` |
| Pawn hash table | Kept between moves (entries are keyed by the pawn hash, so they stay valid); resized/cleared with the thread contexts |

History values are bounded by the gravity update (clamped to ±16000), so entries learned earlier in a game fade as new results come in. Each thread keeps its own copy of these tables.

Thread 0 owns time management and prints `info` lines. When all threads finish, the result from the thread with the greatest completed depth (ties broken by score) is reported as `bestmove`.

### Pondering

`go ponder` starts a search that ignores the time limits and does not send `bestmove` until `ponderhit` or `stop`. `ponderhit` turns it into a normal timed search, with the clock **restarted at the moment of `ponderhit`** (the time spent pondering was free, so the full budget is available). `bestmove` carries a `ponder` move taken from the principal variation when a legal one is available.

### Evaluation

`evaluation.cpp` returns a score in centipawns from the **side to move's** point of view. Each term accumulates a middle-game and an end-game value per colour; the two are blended by game phase:

```
phase  = min(24, Σ pieceWeight)      (N=1, B=1, R=2, Q=4; pawns and kings 0)
score  = (phase × mg + (24 − phase) × eg) / 24
```

**Material and piece-square tables.** PeSTO-style tables with separate mid/end-game values. Material (mg/eg): pawn 82/94, knight 337/281, bishop 365/297, rook 477/512, queen 1025/936. The combined piece+square tables are precomputed in `initEval()`.

| Term | Details |
|---|---|
| **Tempo** | +15 mg / +5 eg for the side to move |
| **Bishop pair** | +20 mg / +40 eg |
| **Mobility** | Per-piece lookup tables (knight, bishop, rook, queen) counting reachable squares that are not occupied by own pieces and not attacked by enemy pawns; separate mg/eg tables |
| **Passed pawns** | Bonus for pawns on relative ranks 3 to 7: mg `10, 20, 40, 70, 120`, eg `20, 40, 70, 120, 200` (cached) |
| **Passed-pawn king distance** | Endgame: −4 per square of own-king distance and +6 per square of enemy-king distance to the promotion square (kept outside the pawn cache because it depends on king squares) |
| **Isolated / doubled pawns** | Isolated −15 mg / −8 eg; doubled −12 mg / −15 eg, charged to every pawn for each other friendly pawn on its file |
| **Backward pawns** | −10 mg / −6 eg |
| **Connected / protected pawns** | Connected +10 / +8; protected (defended by a pawn) +20 / +40 |
| **Pawn hash table** | All pawn-only terms above are cached in a per-thread table of 65,536 entries keyed by the pawn hash |
| **King shield** | +10 mg for each of the king's file and its two neighbouring files whose nearest own pawn in front of the king is within 2 ranks |
| **King danger** | Attack units from enemy N/B/R/Q hitting the king zone, halved without an enemy queen, mapped through a danger table (capped at 500 cp) |
| **King file safety** | −25 mg for an open file and −12 mg for a semi-open file next to the king |
| **Pawn storm** | Penalty growing with how advanced enemy pawns are on the king's files (up to −40 mg) |
| **Virtual mobility** | −3 mg per square a queen would attack from the king's square (exposed king) |
| **Rooks** | Open file +25 mg, semi-open +12 mg; rook on the 7th rank +15 mg / +25 eg when the enemy king is on its back rank |
| **Threats** | Pawn attacks on enemy pieces (+18 mg / +12 eg each); minor-piece attacks on rooks (+30 / +35) and queens (+45 / +50); rook attacks on the queen (+35 / +40) |
| **Outposts** | Knight +25 mg / +15 eg, bishop +15 / +10 on supported squares that enemy pawns can no longer challenge |
| **Bad bishop** | −3 mg / −5 eg per own pawn on the bishop's colour |
| **Space** | +2 mg per safe, controlled square in the enemy half |
| **Material imbalance** | Knights +4 mg each in closed positions (≥ 12 pawns), bishops +4 mg each in open positions (≤ 8 pawns) |
| **Opposite-coloured bishops** | End-game score scaled by 0.75 (or 0.5 with at most two non-pawn pieces left) to reflect drawish tendencies |

Evaluation constants live in `evaluation.h` (tables) and `evaluation.cpp` (the `pesto` namespace of weights), which makes tuning a matter of editing numbers.

---

## Testing and benchmarking

### Automated tests

```bash
make test
```

`tests/run_tests.py` checks the six perft positions below, feeds the engine malformed commands and FENs to confirm it keeps running, and checks that `go depth 200` and negative clocks still return a `bestmove`.

### Perft (move-generator correctness)

`perft.cpp` provides `perft(board, depth)` (bulk-counts leaf nodes at depth 1) and `perftRoot(board, depth)`, which prints a **divide** (per-root-move node counts) followed by the total. From the engine:

```
position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1
go perft 4
```

The last line is `Nodes: 4085603`. The divide omits the promotion letter, so the four promotion moves of a pawn print alike.

**Verified results.** The move generator reproduces the reference node counts for the standard perft suite positions:

| Position | FEN | Depth | Nodes |
|---|---|---|---|
| Start position | `rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1` | 5 | 4,865,609 |
| "Kiwipete" | `r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1` | 4 | 4,085,603 |
| Position 3 | `8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1` | 5 | 674,624 |
| Position 4 | `r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1` | 4 | 422,333 |
| Position 5 | `rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8` | 4 | 2,103,487 |
| Position 6 | `r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10` | 4 | 3,894,594 |

These exercise castling, en passant, promotions (including under-promotion), pins and discovered checks.

### Thread safety and stress tests

Checked on Linux at commit `4b47f71`:

- `make test` passes.
- **ThreadSanitizer** and **AddressSanitizer + UndefinedBehaviorSanitizer** builds: 120 short searches with 8 threads and a 1 MB table, plus longer searches and `quit` during a search. No reports.

These show that no memory or threading errors were detected in those runs. They do not measure playing strength.

To repeat the sanitizer builds:

```bash
make clean && make CXXFLAGS="-O1 -g -std=c++17 -fsanitize=thread"
make clean && make CXXFLAGS="-O1 -g -std=c++17 -fsanitize=address,undefined"
```

### Speed benchmark

`bench [depth]` runs perft from the current position (default depth 7) and prints nodes and nodes per second. It measures move-generation speed, not search speed. Results depend on hardware and compiler flags, so compare builds on the same machine.

### Engine testing workflow

- **UCI smoke test:** `uci` → `isready` → `position startpos` → `go depth 8` and check you get `info` lines and a `bestmove`.
- **Tactics:** feed mate-in-N and tactical FENs with `go depth N` and confirm `score mate N` / the expected PV.
- **Playing strength:** use Cute Chess (`cutechess-cli`) for repeatable engine-vs-engine matches at fixed time controls, same opening book and hardware, and compare builds before/after a change.
- **Threads / ponder:** test `stop` and `quit` during searches with `Threads > 1`, and verify pondering behaviour in your GUI before relying on it.

---

## Regenerating magic numbers

The rook/bishop magic numbers in `magic_nums.h` were produced by `generateMagic_numbers.cpp`, a standalone program (it has its own `main`). For each square it enumerates every blocker subset of the relevant-occupancy mask, then searches for a collision-free multiplier using sparse random candidates (`rand & rand & rand` from an xorshift64 generator, rejecting candidates with too few high bits set), with up to 100,000,000 attempts per square.

```bash
cd bitboards
g++ -O3 -std=c++17 generateMagic_numbers.cpp -o genmagic
./genmagic > magic_nums_new.h   # prints rookMagicNumbers[64] and bishopMagicNumbers[64]
```

The tool prints the two arrays to standard output; paste them into `magic_nums.h` (keeping the `#pragma once` and `#include <cstdint>`) if you ever need to regenerate them. The existing numbers already work, so this is not needed for normal use.

---

## Legacy prototype (`mailbox/`)

The files in `mailbox/` are an **earlier, mailbox-based prototype**. It is kept for history and is **not** used by the engine; its `main.cpp` runs a perft divide on the Kiwipete position. To build it separately:

```bash
cd mailbox
g++ -O2 -std=c++17 main.cpp board.cpp -o legacy
```

---

## Known limitations

1. **Time safety.** The clock budget charges `Move Overhead` (default 30 ms) for every remaining move, but the engine cannot measure your GUI's real latency. If the delay between `go` and the GUI receiving `bestmove` is larger than the option, that difference is paid out of the clock on every move and short games can still be lost on time. Measure it and raise `Move Overhead`. In single-thread self-play at 4s+0.04s with simulated latency, the default of 30 ms lost 5 of 6 games at 35 ms latency and none at 20 ms, while 50 ms lost none at 35 ms latency. Check your own time control for losses on time before relying on a result.
2. **Search gaps.** Quiescence does not search non-capture promotions. The static evaluation is recomputed in several terms instead of sharing attack sets (about three quarters of the run time is spent in the evaluation), which is the main remaining speed opportunity.
3. **Unsupported:** `go nodes`, `go mate`, `go searchmoves`, `debug`, `register`, `MultiPV`, `UCI_Chess960`.
4. **Not implemented:** opening book, endgame tablebases, NNUE.
5. **Compiler:** GCC or Clang only.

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

**The engine ignores `Threads`.** Confirm the GUI sends `setoption name Threads value N`; the option name is case-sensitive.

---

## Author and license

Engine and code by **Pratham Mahajan**.

Released under the [GNU General Public License v3](LICENSE).

Contributions, bug reports and reproducible test positions are welcome.