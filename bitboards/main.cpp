#include "uci.h"
#include<cstdio>
using namespace std;
int main(){
    std::setvbuf(stdout, nullptr, _IONBF, 0);//output buffer
    initUCI();
    return 0;
}