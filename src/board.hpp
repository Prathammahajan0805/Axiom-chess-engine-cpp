#pragma once

#include<iostream>
#include <string>
#include<vector>
#include"bitboards.h"
#include "moves.h"
#include"types.h"
#include<array>

bool isValidFEN(const std::string &fen);

class Board{
    private:
    static const std::string  startingFen;
    void clearBoard();
        
    public:
        std::array<Piece,64> pieceOn;
        std::array<Undo,512> history;
        std::array<Move,512> moveHistory;
        std::array<Bitboard,1024> hashHistory;

        //piece table
        Bitboard pieces[12];
        Bitboard whitePieces;
        Bitboard blackPieces;
        Bitboard occupied;
        Bitboard hash;
        Bitboard pawnHash;
        
        
        //board regularity
        int ply=0;
        int sideToMove;
        int castlingRights;
        int enPassantSquare;
        int whiteKingSquare;
        int blackKingSquare;
        int halfMoveClock;
        
        Board();
        Board(const Board&)            = default;
        Board(Board&&)                 = default;
        Board& operator=(const Board&) = default;
        Board& operator=(Board&&)      = default;
        ~Board()                       = default;

        inline void updateOccupancies(){
            whitePieces =
                pieces[WP] | pieces[WN] | pieces[WB] |
                pieces[WR] | pieces[WQ] | pieces[WK];

            blackPieces =
                pieces[BP] | pieces[BN] | pieces[BB] |
                pieces[BR] | pieces[BQ] | pieces[BK];

            occupied = whitePieces | blackPieces;
        }
        void loadFEN(const std::string &fen);
        std::string toFEN() const;
        void print(Bitboard bb) const;
};