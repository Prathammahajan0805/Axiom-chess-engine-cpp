[Architecture and internals](#architecture-and-internals)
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
## Architecture and internals

Axiom uses a modular UCI architecture. The search operates independently of the evaluation implementation, allowing the engine to use either its classical handcrafted evaluation (HCE) or its neural network evaluation (NNUE).

```mermaid
flowchart LR
    GUI[Chess GUI / UCI client] -->|stdin| UCI[uci.cpp<br/>command loop]
    UCI -->|position| BOARD[Board<br/>bitboards + hashes]
    UCI -->|go| BUDGET[time budget]
    BUDGET --> THREADS[search threads<br/>threadLoop]
    THREADS --> SEARCH[search / quiescence]
    SEARCH --> MOVEGEN[movegen<br/>legal moves]
    SEARCH --> EVAL[Evaluation interface]
    EVAL --> HCE[Classical evaluation<br/>HCE + pawn hash]
    EVAL --> NNUE[Neural evaluation<br/>HalfKP NNUE]
    SEARCH --> TT[(transposition<br/>table)]
    SEARCH --> SEE[SEE]
    MOVEGEN --> ATTACKS[attacks<br/>magic bitboards]
    THREADS -->|info / bestmove| GUI
```

The NNUE network uses a HalfKP feature representation and a neural architecture consisting of a feature transformer followed by fully connected layers. Its architecture, training process and inference implementation are documented separately in [`nnue.md`](nnue.md).

### Evaluation

Axiom supports two evaluation implementations:

- **Classical evaluation (HCE):** A tapered handcrafted evaluation using PeSTO-style piece-square tables, material, mobility, pawn structure, king safety, threats and other positional terms.
- **Neural evaluation (NNUE):** A trained neural network using HalfKP features, a 256-neuron feature transformer for each perspective, and fully connected layers.

The active evaluator is selected through the engine's NNUE configuration. The classical evaluator remains available as an alternative.

The search receives scores in centipawns from the side-to-move's perspective, regardless of which evaluator is active. This keeps the search implementation independent of the evaluation method.

For the complete NNUE architecture, network format, training pipeline and inference details, see [`nnue.md`](nnue.md).

#### Classical evaluation

The classical evaluator is implemented in `evaluation.cpp`. Each term accumulates a middle-game and an end-game value per color; the two are blended by game phase:

```cpp
phase = min(24, sum(pieceWeight));
score = (phase * mg + (24 - phase) * eg) / 24;
```

**Material and piece-square tables.** PeSTO-style tables with separate mid/end-game values. Material (mg/eg): pawn 82/94, knight 337/281, bishop 365/297, rook 477/512, queen 1025/936.

| Term | Details |
|---|---|
| **Tempo** | +15 mg / +5 eg for the side to move |
| **Bishop pair** | +20 mg / +40 eg |
| **Mobility** | Per-piece lookup tables for knights, bishops, rooks and queens |
| **Passed pawns** | Rank-dependent middle-game and end-game bonuses |
| **Pawn structure** | Isolated, doubled, backward, connected and protected pawn terms |
| **King safety** | King shield, king danger, file safety, pawn storms and virtual mobility |
| **Rooks** | Open and semi-open file bonuses, seventh-rank bonuses |
| **Threats** | Bonuses for attacks on enemy pieces |
| **Outposts** | Bonuses for supported minor-piece outposts |
| **Bad bishops** | Penalty based on friendly pawns on the bishop's color |
| **Space** | Bonus for safe, controlled squares in the enemy half |
| **Material imbalance** | Position-dependent knight and bishop adjustments |
| **Opposite-colored bishops** | Endgame score scaling to reflect drawish tendencies |

The classical evaluator's constants live in `evaluation.h` and `evaluation.cpp`.

#### NNUE evaluation

The NNUE evaluator is implemented separately from the classical evaluator. It uses a HalfKP feature transformer to encode the position into two perspective-dependent accumulator vectors. These are concatenated and passed through the dense network to produce a scalar evaluation.

The network architecture and training details are maintained in [`nnue.md`](nnue.md).

---

### NNUE documentation

See [`nnue.md`](nnue.md) for:

- HalfKP feature encoding and perspective handling
- Feature transformer architecture
- Dense network architecture
- Network file format
- Training data preparation and training pipeline
- Calibration and quantization work
- Runtime inference and performance considerations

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

`loadFEN()` reads piece placement, side to move, castling rights, en-passant square and half-move clock, and computes both hashes. The full-move number is ignored. `toFEN()` serializes the **piece-placement field only**. The `Board` is a plain value type (≈31 KB) and is deep-copied for each search thread.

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

`see.cpp` evaluates a capture sequence on one square without making moves. It uses the iterative "swap list" algorithm: repeatedly add the least valuable attacker for the side to move, update the occupancy (which uncovers x-ray sliders behind captured/moving pieces), and at the end negamax the gain list backwards. Handles en-passant removal and avoids capturing with the king into a defended square. A quiet move starts with a gain of zero. Promotions are counted: a promoting move gains (new piece - pawn), and the promoted piece is what the opponent then captures. The swap list is resolved exactly (no sign-only early exit), so the returned value is the true exchange value, and `seeGE` agrees with it for every threshold.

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
- *Insufficient material:* K vs K, K+minor vs K, and K+B vs K+B with same-colored bishops. This is not applied at the root, so the engine still returns a move.

**Pruning, reductions and extensions** (conditions are listed per technique; reverse futility and null-move pruning also run in PV nodes below the root)

| Technique | Conditions and parameters |
|---|---|
| **Check extension** | +1 ply when in check |
| **Singular extension** | depth ≥ 8, TT entry with depth ≥ depth-3, non-upper-bound, non-mate score. Searches the node without the TT move at depth `(depth-1)/2` with `sBeta = ttScore - 2*depth`. If that fails low, the TT move is extended by one ply; if `sBeta ≥ beta`, the node returns `sBeta`. The excluded search neither takes TT cutoffs nor stores to the table |
| **Internal iterative reduction** | depth ≥ 4, no TT entry, not in check → depth - 1 |
| **ProbCut** | depth ≥ 5, non-PV, not in check; tries captures that pass SEE against `beta + 150` with a depth - 4 search |
| **Reverse futility pruning** | depth ≤ 6; margin `120*depth`, +30 if not improving |
| **Razoring** | non-PV, depth ≤ 3, `staticEval + 120*depth < alpha`, confirmed by quiescence |
| **Null-move pruning** | depth ≥ 3, not in check, side has non-pawn material; reduction `R = 2 + depth/6` |
| **Late-move pruning** | non-PV quiet moves, depth ≤ 8, after `3 + 2*depth² (+depth if improving)` quiets |
| **Futility pruning** | non-PV quiet moves, depth ≤ 8; margin `100 + 90*depth (+30 if not improving) + clamp(history/64, 0, 200)` |
| **SEE pruning** | non-PV, depth ≤ 8: skips moves failing `-20*depth²` (captures) / `-50*depth` (quiets), -30 more if not improving |
| **Late-move reductions** | depth ≥ 3, move index ≥ 3, quiet, not in check and not giving check. Base from table `0.75 + ln(depth)·ln(moveIndex)/2.25`, minus `history/8192`, plus 1 if not improving; re-searched at full depth if it beats alpha |
| **"Improving" heuristic** | static eval compared with the eval two plies earlier; tightens/loosens pruning margins |

Moves exempt from quiet pruning: the TT move, killers, the counter-move, moves with strong history (> 4000), and **moves that give check** (decided without making the move by `givesCheck()`: direct, discovered, en-passant, promotion and castling-rook checks). Exempting checks is what lets the engine see quiet mates such as a queen sacrifice followed by a back-rank mate at shallow depth.

**Static-eval correction history.** A table indexed by side to move and the low bits of the pawn hash (`2 × 16384` entries) learns the average error between the static eval and the search result, and adds it back (`eval + corr/256`) to the static evaluation used for pruning decisions. It is updated at the end of non-check nodes, but only when the search result is a trustworthy sample of the static-eval error: not when the result is a fail-low bound whose best move is a capture or promotion, and not when the position is a mate score. This keeps tactical noise out of the table. Pawn captures update the pawn hash, so they select a different entry.

### Move ordering and history heuristics

Moves are scored once per node and picked by selection sort (best remaining first):

| Component | Score |
|---|---|
| TT move | 100000 |
| Captures | `(victim - attacker + 5) * 1000` (MVV-LVA flavor) + `captureHistory/4`, then **+20000** if SEE ≥ 0 or **-30000** if SEE < 0 (bad captures sort last) |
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
pool     = remaining + increment × (mtg - 1) - MoveOverhead × (mtg + 2)     (at least 1 ms)
optimal  = pool / mtg                                                       (at least 1 ms)
hard     = min(3 × optimal, (remaining - MoveOverhead) / 2)                 (at least 1 ms)
```

`optimal` is the base for the soft limit and `hard` is the point where the search is aborted. The overhead is charged for every move still to be played, not once, so when the increment cannot pay for it the pool shrinks and the engine plays faster instead of draining the clock toward zero. The last `Move Overhead` ms are never spent, and a single move never takes more than half of what is left.

`Move Overhead` (default 30 ms) is the per-move time the GUI, pipes and OS need on top of the search. If games are lost on time, measure the real delay between `go` and the GUI receiving `bestmove` and set the option at least that high; a delay larger than the overhead is paid out of the clock on every move.

`movetime T` searches for `T - min(Move Overhead, T/2)` ms with no soft limit or easy-move exit. `depth` alone and `infinite` search without a clock.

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

### Evaluation (hand crafted version)

`evaluation.cpp` returns a score in centipawns from the **side to move's** point of view. Each term accumulates a middle-game and an end-game value per color; the two are blended by game phase:

```
phase  = min(24, Σ pieceWeight)      (N=1, B=1, R=2, Q=4; pawns and kings 0)
score  = (phase × mg + (24 - phase) × eg) / 24
```

**Material and piece-square tables.** PeSTO-style tables with separate mid/end-game values. Material (mg/eg): pawn 82/94, knight 337/281, bishop 365/297, rook 477/512, queen 1025/936. The combined piece+square tables are precomputed in `initEval()`.

| Term | Details |
|---|---|
| **Tempo** | +15 mg / +5 eg for the side to move |
| **Bishop pair** | +20 mg / +40 eg |
| **Mobility** | Per-piece lookup tables (knight, bishop, rook, queen) counting reachable squares that are not occupied by own pieces and not attacked by enemy pawns; separate mg/eg tables |
| **Passed pawns** | Bonus for pawns on relative ranks 3 to 7: mg `10, 20, 40, 70, 120`, eg `20, 40, 70, 120, 200` (cached) |
| **Passed-pawn king distance** | Endgame: -4 per square of own-king distance and +6 per square of enemy-king distance to the promotion square (kept outside the pawn cache because it depends on king squares) |
| **Isolated / doubled pawns** | Isolated -15 mg / -8 eg; doubled -12 mg / -15 eg, charged to every pawn for each other friendly pawn on its file |
| **Backward pawns** | -10 mg / -6 eg |
| **Connected / protected pawns** | Connected +10 / +8; protected (defended by a pawn) +20 / +40 |
| **Pawn hash table** | All pawn-only terms above are cached in a per-thread table of 65,536 entries keyed by the pawn hash |
| **King shield** | +10 mg for each of the king's file and its two neighboring files whose nearest own pawn in front of the king is within 2 ranks |
| **King danger** | Attack units from enemy N/B/R/Q hitting the king zone, halved without an enemy queen, mapped through a danger table (capped at 500 cp) |
| **King file safety** | -25 mg for an open file and -12 mg for a semi-open file next to the king |
| **Pawn storm** | Penalty growing with how advanced enemy pawns are on the king's files (up to -40 mg) |
| **Virtual mobility** | -3 mg per square a queen would attack from the king's square (exposed king) |
| **Rooks** | Open file +25 mg, semi-open +12 mg; rook on the 7th rank +15 mg / +25 eg when the enemy king is on its back rank |
| **Threats** | Pawn attacks on enemy pieces (+18 mg / +12 eg each); minor-piece attacks on rooks (+30 / +35) and queens (+45 / +50); rook attacks on the queen (+35 / +40) |
| **Outposts** | Knight +25 mg / +15 eg, bishop +15 / +10 on supported squares that enemy pawns can no longer challenge |
| **Bad bishop** | -3 mg / -5 eg per own pawn on the bishop's color |
| **Space** | +2 mg per safe, controlled square in the enemy half |
| **Material imbalance** | Knights +4 mg each in closed positions (≥ 12 pawns), bishops +4 mg each in open positions (≤ 8 pawns) |
| **Opposite-colored bishops** | End-game score scaled by 0.75 (or 0.5 with at most two non-pawn pieces left) to reflect drawish tendencies |

Evaluation constants live in `evaluation.h` (tables) and `evaluation.cpp` (the `pesto` namespace of weights), which makes tuning a matter of editing numbers.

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
