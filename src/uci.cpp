#include "uci.h"
#include "TT.h"
#include "board.hpp"
#include "movegen.h"
#include "perft.h"
#include "search.h"
#include "evaluation_nnue.hpp"
#include"moves.h"
#include"makeMove.h"
#include"benchmark.h"

#include "types.h"
#include <algorithm>
#include <sstream>
#include <string>
#include <cmath>
#include <thread>
#include <vector>
#include <atomic>

static const std::string STARTPOS_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
bool ponder=false;
GoParams p;

// ===== multithreading state =====
static int numThreads = 1;
static SharedState shared;
static std::vector<SearchThread> threadContexts;

// Every line the engine prints goes through here, under the same mutex the search threads use for
// their `info` lines, so lines from different threads can never be interleaved.
static void say(const std::string& text){
    std::lock_guard<std::mutex> lock(shared.outputMutex);
    std::cout << text << std::endl;
}
static std::thread dispatcherThread;

using namespace std;

vector<string> splitTokens(string line){
    vector<string> tokens;
    stringstream ss(line);
    string word;
    while(ss>>word) tokens.push_back(word);
    return tokens;
}

//move<->uci
std::string moveToUci(const Move& move) {
    if(move.moveInfo==0) return "0000";
    std::string s = squareToString(getFrom(move)) + squareToString(getTo(move));
    int promo = getPromotionPiece(move);
    if (promo != NO_PIECE) {
        s += (char)tolower(pieceToChar((Piece)promo));
    }
    return s;
}

// join all worker threads to main
void joinSearch(){
    if(dispatcherThread.joinable()) dispatcherThread.join();
}

// stop any running search, then wait for its bestmove
static void stopSearchAndJoin(){
    shared.isPondering.store(false);
    shared.stopSearch.store(true);
    joinSearch();
}

// launch worker threads if any + main thread
// hardMs: the search is aborted at this point. optimalMs: the base for the soft limit (<= hardMs).
void launchSearch(int depth, int64_t hardMs, int64_t optimalMs, Board& board){
    joinSearch();
    newTTSearch();
    //init the shared state
    shared.stopSearch.store(false);
    shared.startNs.store(nowNs(), std::memory_order_relaxed);
    for (auto& c : shared.nodeCounts) c.store(0, std::memory_order_relaxed);
    shared.activeThreads.store(numThreads, std::memory_order_relaxed);
    shared.timeLimitMs = hardMs;
    shared.optimalTimeMs = optimalMs;
    shared.softLimitMs.store(optimalMs);

    Board boardSnapshot = board;//copy of board for thread
    int depthCopy = depth;

    //thread that launches all threads
    dispatcherThread = std::thread([boardSnapshot, depthCopy](){
        // Keep the contexts between searches so history tables survive from move to move.
        // They are rebuilt (all tables zeroed) only on ucinewgame or when Threads changes.
        if ((int)threadContexts.size() != numThreads){
            threadContexts.clear();
            threadContexts.resize(numThreads);
        }

        std::vector<std::thread> workers;
        workers.reserve(numThreads);

        for (int i = 0; i < numThreads; i++){
            threadContexts[i].id = i;
            initSearchThread(threadContexts[i], boardSnapshot);
            workers.emplace_back(threadLoop, std::ref(threadContexts[i]), std::ref(shared), depthCopy);
        }

        for (auto& w : workers){
            if (w.joinable()) w.join();
        }

        // UCI: no bestmove during 'go infinite' / 'go ponder' until stop or ponderhit
        while ((shared.infinite || shared.isPondering.load()) && !shared.stopSearch.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));

        SearchThread& best = pickBestThread(threadContexts);

        std::string output = "bestmove " + moveToUci(best.bestMove);
        // the PV may belong to an aborted iteration, so check it before using it
        if (best.pvLength[0] >= 2 && best.pvTable[0][0].moveInfo == best.bestMove.moveInfo){
            Board after = boardSnapshot;
            Move first = best.bestMove;
            makeMove(after, first);
            MoveList replies = generateMoves<ALL>(after);
            for (int i = 0; i < replies.count; i++)
                if (replies.moves[i].moveInfo == best.pvTable[0][1].moveInfo)
                    output += " ponder " + moveToUci(replies.moves[i]);
        }
        say(output);
    });
}

Move uciToMove(const std::string& moveStr, Board& board) {
    if (moveStr.size() < 4) return Move{0};

    int fromFile = moveStr[0] - 'a';
    int fromRank = moveStr[1] - '1';
    int toFile   = moveStr[2] - 'a';
    int toRank   = moveStr[3] - '1';
    if (fromFile < 0 || fromFile > 7 || fromRank < 0 || fromRank > 7 ||
        toFile   < 0 || toFile   > 7 || toRank   < 0 || toRank   > 7) {
        return Move{0};
    }

    int from = getSquare(fromFile, fromRank);
    int to   = getSquare(toFile, toRank);
    char promoChar = (moveStr.size() > 4) ? (char)tolower(moveStr[4]) : '\0';

    MoveList moves = generateMoves<ALL>(board);
    for (int i = 0; i < moves.count; i++) {
        Move& m = moves.moves[i];
        if (getFrom(m) != from || getTo(m) != to) continue;

        int promo = getPromotionPiece(m);
        if (promoChar == '\0') {
            if (promo == NO_PIECE) return m;
        } else {
            if (promo == NO_PIECE) continue;
            if (tolower(pieceToChar((Piece)promo)) == promoChar) return m;
        }
    }
    return Move{0}; // illegal
}

static constexpr int MAX_SEARCH_DEPTH = 64;
static constexpr int64_t HUGE_TIME_MS = 1LL << 40;
static constexpr int64_t DEFAULT_MOVE_OVERHEAD_MS = 30;
static constexpr int64_t MAX_MOVE_OVERHEAD_MS = 5000;
// Time the GUI / OS / pipe needs per move on top of the search itself (UCI option "Move Overhead").
static int64_t moveOverheadMs = DEFAULT_MOVE_OVERHEAD_MS;

static void clockBudget(int64_t remaining, int64_t inc, int movestogo, int64_t overhead,
                        int64_t& optimalOut, int64_t& hardOut) {
    constexpr int64_t CLAMP = 1LL << 33; // keeps the products below far away from int64 overflow
    remaining = std::clamp<int64_t>(remaining, 0, CLAMP);
    inc       = std::clamp<int64_t>(inc, 0, CLAMP);

    const int mtg = (movestogo > 0) ? std::min(movestogo, 50) : 30;
    int64_t pool = remaining + inc * (mtg - 1) - overhead * (mtg + 2);
    pool = std::max<int64_t>(pool, 1);

    int64_t optimal = std::max<int64_t>(pool / mtg, 1);
    int64_t spendable = std::max<int64_t>(remaining - overhead, 1); // never touch the last `overhead` ms
    int64_t hard = std::max<int64_t>(std::min(optimal * 3, spendable / 2), 1);

    hardOut = hard;
    optimalOut = std::min(optimal, hard);
}

// hardMsOut: abort time. optimalMsOut: base for the soft limit (<= hardMsOut).
void computeSearchBudget(const GoParams& p, Color side, int& depthOut, int64_t& hardMsOut,
                         int64_t& optimalMsOut, Board& board) {
    if(p.perft){
        perftRoot(board, p.depth);
        return;
    }
    if (p.infinite) {
        depthOut = MAX_SEARCH_DEPTH;
        hardMsOut = optimalMsOut = HUGE_TIME_MS;
        return;
    }
    if (p.movetime >= 0) {
        // answer a little early so the move still arrives inside movetime (at most half of it is held back)
        int64_t margin = std::min(moveOverheadMs, p.movetime / 2);
        depthOut = MAX_SEARCH_DEPTH;
        hardMsOut = optimalMsOut = std::max<int64_t>(p.movetime - margin, 1);
        return;
    }
    if (p.depth > 0 && p.wtime < 0 && p.btime < 0) {
        depthOut = std::min(p.depth, MAX_SEARCH_DEPTH);
        hardMsOut = optimalMsOut = HUGE_TIME_MS;
        return;
    }
    if (p.wtime != -1 || p.btime != -1) { // GUIs may send negative clocks
        int64_t remaining = (side == WHITE) ? p.wtime : p.btime;
        int64_t inc       = (side == WHITE) ? p.winc  : p.binc;
        clockBudget(remaining, inc, p.movestogo, moveOverheadMs, optimalMsOut, hardMsOut);

        depthOut = (p.depth > 0) ? std::min(p.depth, MAX_SEARCH_DEPTH) : MAX_SEARCH_DEPTH;
        return;
    }
    depthOut = MAX_SEARCH_DEPTH;
    hardMsOut = optimalMsOut = HUGE_TIME_MS;
}

GoParams parseGo(const std::vector<std::string>& tokens) {
    p = GoParams();
    ponder = false;
    for (size_t i = 1; i < tokens.size(); i++) {
        if (tokens[i] == "depth" && i + 1 < tokens.size())      p.depth = stoi(tokens[++i]);
        else if (tokens[i] == "movetime" && i + 1 < tokens.size())p.movetime = stoll(tokens[++i]);
        else if (tokens[i] == "wtime" && i + 1 < tokens.size())p.wtime = stoll(tokens[++i]);
        else if (tokens[i] == "btime" && i + 1 < tokens.size())p.btime = stoll(tokens[++i]);
        else if (tokens[i] == "winc" && i + 1 < tokens.size())p.winc = stoll(tokens[++i]);
        else if (tokens[i] == "binc" && i + 1 < tokens.size())p.binc = stoll(tokens[++i]);
        else if (tokens[i] == "movestogo" && i + 1 < tokens.size())p.movestogo= stoi(tokens[++i]);
        else if (tokens[i] == "nodes" && i + 1 < tokens.size()) p.nodes = std::max<int64_t>(stoll(tokens[++i]), 0);
        else if (tokens[i] == "softnodes" && i + 1 < tokens.size()) p.softNodes = std::max<int64_t>(stoll(tokens[++i]), 0);
        else if (tokens[i] == "infinite") p.infinite = true;
        else if (tokens[i] == "ponder") ponder=true;
        else if( tokens[i] == "perft" && i+1<tokens.size()) {p.depth=stoi(tokens[i+1]); p.perft=true; i++;}
    }
    return p;
}

//position [fen <fenstring>] [startpos] moves <move1>...<moven>
void applyPositionCommand(const vector<string>& tokens, Board& board){
    size_t ind=1;
    if(ind>=tokens.size()) return;
    if(tokens[ind]=="startpos"){
        board.loadFEN(STARTPOS_FEN);
        ind++;
    }else if(tokens[ind]=="fen"){
        ind++;
        string fen;
        while(ind<tokens.size() && tokens[ind]!="moves"){
            if(!fen.empty()) fen+=" ";
            fen+=tokens[ind];
            ind++;
        }
        if(!isValidFEN(fen)){
            say("info string invalid FEN, position unchanged");
            return;
        }
        Board candidate=board;
        candidate.loadFEN(fen);
        // the side that just moved cannot be left in check
        if(isInCheck(Color(candidate.sideToMove^1),candidate)){
            say("info string illegal position, position unchanged");
            return;
        }
        board=candidate;
    }else{
        return;
    }
    if(ind<tokens.size() && tokens[ind]=="moves"){
        ind++;
        for (; ind < tokens.size(); ind++) {
            Move m = uciToMove(tokens[ind], board);
            if (m.moveInfo == 0) break;
            makeMove(board, m);
            // nothing before an irreversible move can repeat: keep the undo stack short
            // the cap leaves room for the search in the fixed-size undo stack
            if (board.halfMoveClock == 0 || board.ply >= 300) board.ply = 0;
        }
    }
}

void applySetOption(const vector<string>& tokens){
    if (tokens.size() < 5) return;
    if (tokens[1] != "name") return;
    string name;
    size_t valueIdx = 0;
    for (size_t i = 2; i < tokens.size(); i++){
        if (tokens[i] == "value"){
            if (i + 1 < tokens.size()) valueIdx = i + 1;
            break;
        }
        name += (name.empty() ? "" : " ") + tokens[i];
    }
    if (valueIdx == 0 || name.empty()) return;
    // the UCI spec says option names are case insensitive
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c){ return (char)std::tolower(c); });

    if (name == "threads"){
        stopSearchAndJoin();
        int n = stoi(tokens[valueIdx]);
        numThreads = std::clamp(n, 1, 256);
        threadContexts.clear(); // new thread count: start from fresh history tables
    } else if (name == "hash"){
        stopSearchAndJoin();
        int mb = stoi(tokens[valueIdx]);
        resizeTT(mb);
    } else if (name == "move overhead" || name == "moveoverhead"){ // alias: no space to quote on a command line
        moveOverheadMs = std::clamp<int64_t>(stoll(tokens[valueIdx]), 0, MAX_MOVE_OVERHEAD_MS);
    } else if (name == "usennue"){
        stopSearchAndJoin(); // the evaluation must not change under a running search
        string v = tokens[valueIdx];
        std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c){ return (char)std::tolower(c); });
        nnue_rt::setEnabled(v == "true");
        if (nnue_rt::active()) say("info string NNUE evaluation enabled");
        else if (nnue_rt::isEnabled()) say("info string UseNNUE is on but no network is loaded: set EvalFile first, hand-written eval stays in use");
        else say("info string NNUE evaluation disabled, hand-written eval in use");
    } else if (name == "evalfile"){
        stopSearchAndJoin();
        string path;
        for (size_t i = valueIdx; i < tokens.size(); i++) path += (path.empty() ? "" : " ") + tokens[i];
        string msg;
        const bool ok = nnue_rt::loadFile(path, msg);
        say("info string " + msg + (ok ? "" : " (previous network, if any, kept)"));
    }
}

void initUCI(){
    Board board;
    string line;
    resizeTT(16);
    while(getline(cin,line)){
        vector<string> tokens=splitTokens(line);
        if(tokens.empty()) continue;
        const string cmd=tokens.front();
        try{
        if(cmd=="uci"){
            say("id name Axiom 1.0\n"
                "id author Pratham Mahajan\n"
                "option name Threads type spin default 1 min 1 max 256\n"
                "option name Hash type spin default 16 min 1 max 4096\n"
                "option name Move Overhead type spin default " + std::to_string(DEFAULT_MOVE_OVERHEAD_MS) +
                " min 0 max " + std::to_string(MAX_MOVE_OVERHEAD_MS) + "\n"
                "option name Ponder type check default false\n"
                "option name UseNNUE type check default true\n"
                "option name EvalFile type string default <empty>\n"
                "info string " + nnue_rt::startupMessage() + "\n"
                "info string evaluation: " + string(nnue_rt::active() ? "NNUE" : "hand-written") + "\n"
                "uciok");
        }
        else if(cmd=="isready"){
            say("readyok");
        }
        else if(cmd=="ucinewgame"){
            stopSearchAndJoin();
            board.loadFEN(STARTPOS_FEN);
            clearTT();
            threadContexts.clear();
        }else if(cmd=="position"){
            stopSearchAndJoin();
            applyPositionCommand(tokens,board);
        }else if(cmd=="go"){
            stopSearchAndJoin();
            p=parseGo(tokens);
            if(p.perft){ if(p.depth > 0) perftRoot(board, p.depth); continue; }
            shared.infinite = p.infinite;
            shared.useSoftLimit = p.movetime < 0;
            int depth;
            int64_t hardMs, optimalMs;
            computeSearchBudget(p,Color(board.sideToMove), depth, hardMs, optimalMs, board);
            shared.nodeLimit.store((uint64_t)p.nodes, std::memory_order_relaxed);
            shared.softNodeLimit.store((uint64_t)p.softNodes, std::memory_order_relaxed);
            shared.isPondering.store(ponder);
            launchSearch(depth, hardMs, optimalMs, board);
        }
        else if(cmd=="setoption"){
            applySetOption(tokens);
        }
        else if(cmd=="stop"){
            stopSearchAndJoin();
        }
        else if(cmd=="quit"){
            break;
        }else if(cmd=="ponderhit"){
            // the opponent played the expected move: our own time starts now, not when pondering began
            // (restart the clock first, so a search thread never sees "not pondering" with the old start)
            if (shared.isPondering.load()) {
                shared.startNs.store(nowNs(), std::memory_order_relaxed);
                shared.isPondering.store(false);
            }
        }
        else if(cmd=="bench"){
            int benchDepth=7;
            if(1<tokens.size()){
                benchDepth=stoi(tokens[1]);
            }
            if(benchDepth>0) bench(board,benchDepth);
        }
        }catch(const std::exception&){
            say("info string could not execute: " + line);
        }
    }
    stopSearchAndJoin(); // also covers stdin closing without 'quit'
}