#pragma once
#include"bitboards.h"
#include"magic_nums.h"
#include <cstdint>

// inline: this is called for every sliding-piece attack lookup
inline uint64_t magicIndex(Bitboard occupied, Bitboard m, int shift, Bitboard mask){
    return ((occupied & mask) * m) >> shift;
}
