# Changelog

All notable changes to Axiom are documented here.

## [Unreleased]

### Added
- `go nodes N` (hard node limit, exact and reproducible with one thread) and `go softnodes N` (stop after the depth that reaches N nodes).

## [1.0.0] - 2026-12-08

### Added
- Initial public release of Axiom Chess Engine.
- UCI protocol support for compatibility with chess GUIs.
- Bitboard-based board representation.
- Magic bitboards for sliding-piece attack generation.
- Legal move generation, including castling, en passant, and promotions.
- Iterative deepening and alpha-beta search.
- Principal Variation Search (PVS).
- Quiescence search.
- Late Move Reductions (LMR).
- Null-move pruning and ProbCut.
- Aspiration windows.
- Zobrist hashing and transposition table.
- Static Exchange Evaluation (SEE).
- Move ordering and handcrafted positional evaluation.
- Multithreaded search.
- Time management and pondering support.

### Testing
- Verified UCI protocol compatibility.
- Tested against Stockfish using Cute Chess.
- Validated using automated Python test suite.

### Notes
- This release uses handcrafted evaluation (HCE).
- NNUE evaluation is not included in this version.
