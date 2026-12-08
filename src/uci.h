#pragma once
#include<iostream>
#include"board.hpp"
struct GoParams {
    int depth       = 0;
    int64_t movetime = -1;
    int64_t wtime = -1, btime = -1, winc = 0, binc = 0; //go wtime btime movestogo
    int movestogo   = -1;       //go wtime btime movestogo
    bool infinite   = false;
    bool perft=false;       // go perft
    int64_t nodes = 0;      // go nodes n
    int64_t softNodes = 0;  // go softnodes n
};
extern bool ponder;
extern GoParams p;
std::string moveToUci(const Move& move);
void initUCI();