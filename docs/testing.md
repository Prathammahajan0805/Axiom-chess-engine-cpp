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
- **Threads / ponder:** test `stop` and `quit` during searches with `Threads > 1`, and verify pondering behavior in your GUI before relying on it.

---
## Known limitations

1. **Time safety.** The clock budget charges `Move Overhead` (default 30 ms) for every remaining move, but the engine cannot measure your GUI's real latency. If the delay between `go` and the GUI receiving `bestmove` is larger than the option, that difference is paid out of the clock on every move and short games can still be lost on time. Measure it and raise `Move Overhead`. In single-thread self-play at 4s+0.04s with simulated latency, the default of 30 ms lost 5 of 6 games at 35 ms latency and none at 20 ms, while 50 ms lost none at 35 ms latency. Check your own time control for losses on time before relying on a result.
2. **Search gaps.** Quiescence does not search non-capture promotions. The static evaluation is recomputed in several terms instead of sharing attack sets (about three quarters of the run time is spent in the evaluation), which is the main remaining speed opportunity.
3. **Unsupported:** `go nodes`, `go mate`, `go searchmoves`, `debug`, `register`, `MultiPV`, `UCI_Chess960`.
4. **Not implemented:** opening book, endgame tablebases, NNUE.
5. **Compiler:** GCC or Clang only.

---