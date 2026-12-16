#include "uci.h"
#include"benchmark.h"
#include "evaluation_nnue.hpp"
#include<cstdio>
using namespace std;
int main(int argc, char* argv[]) {
    cout<<"Axiom 2.0.0 by Pratham Mahajan"<<endl;
    setvbuf(stdout, nullptr, _IONBF, 0);
    nnue_rt::autoLoad(argv[0]);
    if (argc > 1 && std::string(argv[1]) == "bench") {
        int depth = (argc > 2) ? std::atoi(argv[2]) : 11;
        if (depth <= 0) depth = 11;
        runSearchBench(depth);
        return 0;
    }
    initUCI();
    return 0;
}