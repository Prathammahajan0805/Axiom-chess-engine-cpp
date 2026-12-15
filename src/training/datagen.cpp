// Self-play data generator. Writes "FEN;result" lines (1.0, 0.5 or 0.0 from White's point of view).
// Build from the repository root (all engine sources except main.cpp and the magic generator):
//   g++ -O3 -std=c++17 -march=native -DNDEBUG -pthread -Isrc \
//       $(ls src/*.cpp | grep -v -e '/main.cpp' -e generateMagic_numbers.cpp) \
//       src/training/datagen.cpp -o datagen

#include "../TT.h"
#include "../board.hpp"
#include "../evaluation.h"
#include "../makeMove.h"
#include "../movegen.h"
#include "../search.h"
#include "../types.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

struct Options {
    std::string out = "raw.txt";
    uint64_t seed = 1;
    long long games = 0;            // stop after this many games (0 = no limit)
    long long positions = 1000000;  // stop after this many positions (0 = no limit)
    uint64_t softNodes = 2000;      // finish the depth that reaches this many nodes
    uint64_t hardNodes = 0;         // hard cap per search (0 = 8 x softNodes)
    int hashMB = 16;
    int randomPlies = 8;            // random legal moves at the start (+0 or +1, so both colors get to move first)
    int openingMaxScore = 300;      // reject openings whose first search is outside +-this (cp)
    int maxScore = 2500;            // do not record positions outside +-this (cp, own search)
    double keep = 0.5;              // probability to keep an eligible position
    double randMoveProb = 0.01;     // chance of a random move instead of the search move ...
    int randMoveMaxPly = 40;        // while gamePly is below this
    int adjScore = 1200;            // win adjudication score >= this for adjPlies plies in a row
    int adjPlies = 6;
    int maxGamePly = 400;           // longer games are scored as draws
    bool verify = false;            // re-parse every written FEN and compare hashes (debug)
};

std::atomic<bool> g_stop{false};
void onSigInt(int) { g_stop.store(true); }

void usage() {
    std::fprintf(stderr,
        "datagen options (defaults in brackets):\n"
        "  --out FILE            output file [raw.txt]\n"
        "  --seed N              RNG seed, use a different one per process [1]\n"
        "  --positions N         stop after N positions, 0 = unlimited [1000000]\n"
        "  --games N             stop after N games, 0 = unlimited [0]\n"
        "  --softnodes N         node budget per move (completes the depth that reaches it) [2000]\n"
        "  --hardnodes N         hard cap per move, 0 = 8 x softnodes [0]\n"
        "  --hash MB             transposition table size [16]\n"
        "  --random-plies N      random opening plies [8]\n"
        "  --opening-max CP      reject openings outside +-CP [300]\n"
        "  --max-score CP        do not record positions outside +-CP [2500]\n"
        "  --keep P              keep probability of eligible positions [0.5]\n"
        "  --rand-move P         probability of a random move early in the game [0.01]\n"
        "  --rand-move-ply N     ... only below this game ply [40]\n"
        "  --adj-score CP        win adjudication threshold [1200]\n"
        "  --adj-plies N         ... for this many plies in a row [6]\n"
        "  --max-ply N           games longer than this are draws [400]\n"
        "  --verify              re-parse each FEN and compare hashes (slow, for testing)\n");
}

Options parseArgs(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> const char* {
            if (i + 1 >= argc) { usage(); std::exit(1); }
            return argv[++i];
        };
        if (a == "--out") o.out = next();
        else if (a == "--seed") o.seed = std::strtoull(next(), nullptr, 10);
        else if (a == "--positions") o.positions = std::atoll(next());
        else if (a == "--games") o.games = std::atoll(next());
        else if (a == "--softnodes") o.softNodes = std::strtoull(next(), nullptr, 10);
        else if (a == "--hardnodes") o.hardNodes = std::strtoull(next(), nullptr, 10);
        else if (a == "--hash") o.hashMB = std::atoi(next());
        else if (a == "--random-plies") o.randomPlies = std::atoi(next());
        else if (a == "--opening-max") o.openingMaxScore = std::atoi(next());
        else if (a == "--max-score") o.maxScore = std::atoi(next());
        else if (a == "--keep") o.keep = std::atof(next());
        else if (a == "--rand-move") o.randMoveProb = std::atof(next());
        else if (a == "--rand-move-ply") o.randMoveMaxPly = std::atoi(next());
        else if (a == "--adj-score") o.adjScore = std::atoi(next());
        else if (a == "--adj-plies") o.adjPlies = std::atoi(next());
        else if (a == "--max-ply") o.maxGamePly = std::atoi(next());
        else if (a == "--verify") o.verify = true;
        else { 
            usage(); 
            std::exit(1); 
        }
    }
    if (o.hardNodes == 0) o.hardNodes = o.softNodes * 8;
    if (o.maxGamePly > 480) o.maxGamePly = 480;  // board history arrays hold 512 plies
    return o;
}

std::string fullFEN(const Board& b, int gamePly) {
    std::string f = b.toFEN();
    f += (b.sideToMove == WHITE) ? " w " : " b ";
    std::string c;
    if (b.castlingRights & WHITE_KINGSIDE) c += 'K';
    if (b.castlingRights & WHITE_QUEENSIDE) c += 'Q';
    if (b.castlingRights & BLACK_KINGSIDE) c += 'k';
    if (b.castlingRights & BLACK_QUEENSIDE) c += 'q';
    f += c.empty() ? "-" : c;
    f += ' ';
    f += (b.enPassantSquare == NO_SQUARE) ? std::string("-") : squareToString(b.enPassantSquare);
    f += ' ' + std::to_string(b.halfMoveClock) + ' ' + std::to_string(1 + gamePly / 2);
    return f;
}

bool insufficientMaterial(const Board& b) {
    if (b.pieces[WP] | b.pieces[BP] | b.pieces[WR] | b.pieces[BR] | b.pieces[WQ] | b.pieces[BQ]) return false;
    int minors = popCount(b.pieces[WN]) + popCount(b.pieces[BN]) + popCount(b.pieces[WB]) + popCount(b.pieces[BB]);
    return minors <= 1;
}


class Searcher {
public:
    struct Result {
        Move best{0};
        int score = 0;      // cp side to move POV
        int depth = 0;      // last completed depth 0 = nothing completed
        uint64_t nodes = 0;
    };

    explicit Searcher(const Options& o) : opt(o) { newGame(); }

    void newGame() {
        ctx = std::make_unique<SearchThread>();  // fresh history tables
        clearTT();
    }

    Result go(const Board& b) {
        newTTSearch();
        shared.stopSearch.store(false);
        shared.startNs.store(nowNs(), std::memory_order_relaxed);
        for (auto& c : shared.nodeCounts) c.store(0, std::memory_order_relaxed);
        shared.activeThreads.store(1, std::memory_order_relaxed);
        shared.timeLimitMs = 1LL << 40;
        shared.optimalTimeMs = 1LL << 40;
        shared.softLimitMs.store(1LL << 40);
        shared.useSoftLimit = false;
        shared.infinite = false;
        shared.isPondering.store(false);
        shared.nodeLimit.store(opt.hardNodes, std::memory_order_relaxed);
        shared.softNodeLimit.store(opt.softNodes, std::memory_order_relaxed);

        ctx->id = 0;
        initSearchThread(*ctx, b);
        threadLoop(*ctx, shared, 64);

        Result r;
        r.best = ctx->bestMove;
        r.score = ctx->lastScore;
        r.depth = ctx->completedDepth;
        r.nodes = ctx->nodes;
        return r;
    }

private:
    Options opt;
    SharedState shared;
    std::unique_ptr<SearchThread> ctx;
};

struct Stats {
    long long games = 0, rejectedOpenings = 0, positions = 0, duplicates = 0;
    uint64_t searches = 0, depthSum = 0, nodeSum = 0;
    long long w = 0, d = 0, l = 0;
};

}  // namespace

int main(int argc, char** argv) {
    Options o = parseArgs(argc, argv);
    std::signal(SIGINT, onSigInt);
    std::signal(SIGTERM, onSigInt);

    std::cout.rdbuf(nullptr);  // silence the engines info depth ... lines our logs go to stderr

    Board board;  // builds attack tables zobrist keys eval tables once
    resizeTT(o.hashMB);

    static const char* START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

    std::mt19937_64 rng(o.seed);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    Searcher searcher(o);
    std::unordered_set<uint64_t> seen;
    seen.reserve(1 << 20);

    std::ofstream out(o.out, std::ios::app);
    if (!out) { std::fprintf(stderr, "cannot open %s\n", o.out.c_str()); return 1; }

    Stats st;
    auto t0 = std::chrono::steady_clock::now();
    auto lastLog = t0;

    while (!g_stop.load()) {
        if (o.positions > 0 && st.positions >= o.positions) break;
        if (o.games > 0 && st.games >= o.games) break;

        board.loadFEN(START);
        searcher.newGame();
        std::vector<uint64_t> reps;  // hashes since the last irreversible move
        reps.push_back(board.hash);
        int gamePly = 0;

        auto play = [&](Move m) {
            makeMove(board, m);
            gamePly++;
            if (board.halfMoveClock == 0 || board.ply >= 300) { board.ply = 0; reps.clear(); }
            reps.push_back(board.hash);
        };

        const int nRandom = o.randomPlies + (int)(rng() & 1);
        bool ok = true;
        for (int i = 0; i < nRandom; i++) {
            MoveList ml = generateMoves<ALL>(board);
            if (ml.count == 0) { ok = false; break; }
            play(ml.moves[rng() % ml.count]);
        }
        if (ok) {
            MoveList ml = generateMoves<ALL>(board);
            ok = ml.count > 0;
        }
        if (ok) {  // balanced opening only
            Searcher::Result r = searcher.go(board);
            if (r.depth == 0 || std::abs(r.score) > o.openingMaxScore) ok = false;
        }
        if (!ok) { st.rejectedOpenings++; continue; }

        const int recordFrom = gamePly;
        std::vector<std::string> pending;
        double result = 0.5;
        int winStreak = 0, loseStreak = 0;  // White POV adjudication counters

        while (true) {
            MoveList ml = generateMoves<ALL>(board);
            const bool inCheck = isInCheck((Color)board.sideToMove, board);
            if (ml.count == 0) {
                result = inCheck ? (board.sideToMove == WHITE ? 0.0 : 1.0) : 0.5;
                break;
            }
            if (board.halfMoveClock >= 100 || insufficientMaterial(board) || gamePly >= o.maxGamePly) { result = 0.5; break; }
            {
                int rep = 0;
                for (uint64_t h : reps) rep += (h == board.hash);
                if (rep >= 3) { result = 0.5; break; }
            }

            Searcher::Result r = searcher.go(board);
            Move mv = r.best;
            if (r.depth == 0) mv = ml.moves[rng() % ml.count];  // nothing completed should not happen
            else { st.searches++; st.depthSum += r.depth; st.nodeSum += r.nodes; }

            const bool mate = std::abs(r.score) >= MATE_SCORE - 1000;
            const int whiteScore = (board.sideToMove == WHITE) ? r.score : -r.score;
            if (r.depth > 0) {
                winStreak = (whiteScore >= o.adjScore) ? winStreak + 1 : 0;
                loseStreak = (whiteScore <= -o.adjScore) ? loseStreak + 1 : 0;
                if (mate) {  // forced mate on the board: adjudicate right away
                    result = whiteScore > 0 ? 1.0 : 0.0;
                    break;
                }
                if (winStreak >= o.adjPlies) { result = 1.0; break; }
                if (loseStreak >= o.adjPlies) { result = 0.0; break; }
            }

            bool randomMove = false;
            if (gamePly < o.randMoveMaxPly && unit(rng) < o.randMoveProb) {
                mv = ml.moves[rng() % ml.count];
                randomMove = true;
            }
            const bool quiet = !inCheck && !isCapture(mv) && getPromotionPiece(mv) == NO_PIECE;
            if (!randomMove && r.depth > 0 && !mate && quiet && std::abs(r.score) <= o.maxScore &&
                gamePly >= recordFrom && unit(rng) < o.keep) {
                if (seen.insert(board.hash).second) {
                    std::string fen = fullFEN(board, gamePly);
                    if (o.verify) {
                        Board t;
                        t.loadFEN(fen);
                        if (t.hash != board.hash || t.pawnHash != board.pawnHash || t.sideToMove != board.sideToMove) {
                            std::fprintf(stderr, "FEN round-trip mismatch: %s\n", fen.c_str());
                            std::abort();
                        }
                    }
                    pending.push_back(std::move(fen));
                } else {
                    st.duplicates++;
                }
            }

            play(mv);
        }
        const char* res = result == 1.0 ? "1.0" : (result == 0.0 ? "0.0" : "0.5");
        for (const auto& fen : pending) out << fen << ';' << res << '\n';
        out.flush();
        st.positions += (long long)pending.size();
        st.games++;
        (result == 1.0 ? st.w : result == 0.0 ? st.l : st.d)++;

        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<double>(now - lastLog).count() >= 15.0) {
            lastLog = now;
            double secs = std::chrono::duration<double>(now - t0).count();
            std::fprintf(stderr,
                "[seed %llu] games %lld  positions %lld  (%.1f pos/s)  avg depth %.1f  avg nodes %.0f  W/D/L %lld/%lld/%lld  dup %lld  rejected openings %lld\n",
                (unsigned long long)o.seed, st.games, st.positions, st.positions / secs,
                st.searches ? (double)st.depthSum / st.searches : 0.0,
                st.searches ? (double)st.nodeSum / st.searches : 0.0,
                st.w, st.d, st.l, st.duplicates, st.rejectedOpenings);
        }
    }

    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr,
        "[seed %llu] done: games %lld  positions %lld in %.0fs (%.1f pos/s)  avg depth %.1f  avg nodes %.0f  W/D/L %lld/%lld/%lld\n",
        (unsigned long long)o.seed, st.games, st.positions, secs, secs > 0 ? st.positions / secs : 0.0,
        st.searches ? (double)st.depthSum / st.searches : 0.0,
        st.searches ? (double)st.nodeSum / st.searches : 0.0, st.w, st.d, st.l);
    return 0;
}
