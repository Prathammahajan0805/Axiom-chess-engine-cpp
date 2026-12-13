
#pragma once

#include "../board.hpp"
#include <array>
#include <cassert>

namespace nnue {

constexpr int FEATURE_COUNT = 40960;
constexpr int MAX_ACTIVE_FEATURES = 30;

struct FeatureSet {
    std::array<int, MAX_ACTIVE_FEATURES> indices{};
    int count = 0;
};

inline int orientSquare(int sq, Color perspective) {
    return perspective == BLACK ? (sq ^ 56) : sq;
}

inline int getFeatureIndex(int kingSq,Piece piece,int pieceSq,Color perspective) {
    assert(piece != WK && piece != BK);
    assert(piece >= WP && piece <= BK);
    assert(kingSq >= 0 && kingSq < 64);
    assert(pieceSq >= 0 && pieceSq < 64);

    int relativeColor = pieceColor(piece) == perspective ? 0 : 1;

    int pieceType = static_cast<int>(piece) % 6;

    int orientedKing = orientSquare(kingSq, perspective);
    int orientedPiece = orientSquare(pieceSq, perspective);

    return (
        (orientedKing * 10 + relativeColor * 5 + pieceType) * 64 + orientedPiece
    );
}

inline FeatureSet extractHalfKP( const Board& board,Color perspective) {
    FeatureSet result;

    int kingSq = perspective == WHITE? board.whiteKingSquare: board.blackKingSquare;

    assert(kingSq >= 0 && kingSq < 64);

    for (int sq = 0; sq < 64; sq++) {
        Piece piece = board.pieceOn[sq];

        if (piece == NO_PIECE || piece == WK || piece == BK)
            continue;

        assert(result.count < MAX_ACTIVE_FEATURES);

        result.indices[result.count++] = getFeatureIndex(kingSq, piece, sq, perspective);
    }

    return result;
}

} // namespace nnue
