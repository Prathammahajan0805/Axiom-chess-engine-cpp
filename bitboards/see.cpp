#include"see.h"
#include "attacks.h"
#include "bitboards.h"
#include "board.hpp"
#include "types.h"
#include <algorithm>
#include <cmath>

Bitboard attackersTo(const Board& board,int square,Bitboard occ){
    Bitboard attackers=0ull;
    attackers |= (pawnAttacks[WHITE][square] & board.pieces[BP]) | (pawnAttacks[BLACK][square] & board.pieces[WP]);
    attackers |= (knightAttacks[square]) & (board.pieces[BN] | board.pieces[WN]);
    Bitboard bishopsAndQueens = board.pieces[WQ] | board.pieces[WB] | board.pieces[BQ] | board.pieces[BB];
    attackers |= bishopsAndQueens & getBishopAttacks(square,occ);
    Bitboard rooksAndQueens = board.pieces[WQ] | board.pieces[WR] | board.pieces[BQ] | board.pieces[BR];
    attackers |= getRookAttacks(square,occ) & rooksAndQueens;
    attackers |= kingAttacks[square] & (board.pieces[WK] | board.pieces[BK]);
    return attackers & occ;
}
int leastValuableAttacker(const Board& board, Bitboard attackers, int side, Piece& outPiece) {
    for (int type = 0; type <= 5; type++) {           
        Piece p = (Piece)(side * 6 + type);            
        Bitboard subset = attackers & board.pieces[p];
        if (subset) {
            outPiece = p;
            return bitScan(subset);
        }
    }
    return -1;
}
// Static exchange evaluation: the material the side making `move` wins or loses if both sides keep
// recapturing on the destination square with their least valuable attacker (either side may stop).
//
// gain[d] is the swing for the side that makes capture d, assuming the exchange ends right there:
//   gain[0] = what the move itself wins (victim, plus the promotion bonus),
//   gain[d] = (value of the piece that capture d takes) - gain[d-1].
// Every gain[d] is recorded only after capture d is known to be possible, then the list is resolved
// from the back with the negamax step gain[d-1] = -max(-gain[d-1], gain[d]). Do not cut the loop short
// when the running score looks negative: that preserves the sign but not the value, and the search
// compares SEE against negative thresholds.
int see(const Board& board, const Move& move) {
    const int toSq   = getTo(move);
    const int fromSq = getFrom(move);
    const Piece movedPiece = (Piece)getMovedPiece(move);
    const int promo = getPromotionPiece(move);

    int gain[32];
    int d = 0;

    // value of the piece now standing on toSq (the promoted piece after a promotion)
    int pieceOnSquare = SEE_VALUE[(promo != NO_PIECE ? promo : movedPiece) % 6];
    gain[0] = isCapture(move) ? SEE_VALUE[getCapturedPiece(move) % 6] : 0;
    if (promo != NO_PIECE) gain[0] += SEE_VALUE[promo % 6] - SEE_VALUE[WP];

    // occupancy after the move: the mover left fromSq, an en-passant victim is gone
    Bitboard occ = board.occupied & ~(1ull << fromSq);
    if (isEnPassant(move)) occ &= ~(1ull << (pieceColor(movedPiece) == WHITE ? toSq - 8 : toSq + 8));

    Color side = (Color)!board.sideToMove;
    Bitboard attackers = attackersTo(board, toSq, occ);

    while (d < 30) {
        Piece next;
        const int lva = leastValuableAttacker(board, attackers, side, next);
        if (lva == -1) break; // nobody left to recapture

        if (next % 6 == WK) { // the king may only capture if nothing of the other side still attacks the square
            const Bitboard theirs = (side == WHITE) ? board.blackPieces : board.whitePieces;
            if (attackersTo(board, toSq, occ & ~(1ull << lva)) & theirs) break;
        }

        d++;
        gain[d] = pieceOnSquare - gain[d - 1];
        pieceOnSquare = SEE_VALUE[next % 6];

        occ &= ~(1ull << lva);                 // the capturing piece leaves its square (may uncover an x-ray)
        attackers = attackersTo(board, toSq, occ);
        side = (Color)!side;
    }

    while (d > 0) { // resolve from the back: each side may stop recapturing
        gain[d - 1] = -std::max(-gain[d - 1], gain[d]);
        d--;
    }
    return gain[0];
}
