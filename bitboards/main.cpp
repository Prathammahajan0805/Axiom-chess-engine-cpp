#include "uci.h"
#include"benchmark.h"
#include<cstdio>
using namespace std;
int main(int argc, char* argv[]) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::string(argv[1]) == "bench") {
        int depth = (argc > 2) ? std::atoi(argv[2]) : 11;
        if (depth <= 0) depth = 11;
        runSearchBench(depth);
        return 0;
    }
    initUCI();
    return 0;
}