#pragma once
#include<array>
#include"../board.hpp"
namespace nnue{
    constexpr int FEATURE_COUNT=40960;
    constexpr int MAX_ACTIVE_FEATURES=30;
    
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

        return ((orientedKing * 10 + relativeColor * 5 + pieceType) * 64 + orientedPiece);
    }
    
};