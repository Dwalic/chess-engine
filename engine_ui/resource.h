#pragma once

// Piece images are embedded as RCDATA resources. The identifier of a piece is
// IDR_PIECE_BASE + colour * 6 + (type - 1), where colour is 0 for White and 1
// for Black and type follows chess::PieceType (Pawn = 1 ... King = 6).
#define IDR_PIECE_BASE 200

#define IDR_PIECE_WP 200
#define IDR_PIECE_WN 201
#define IDR_PIECE_WB 202
#define IDR_PIECE_WR 203
#define IDR_PIECE_WQ 204
#define IDR_PIECE_WK 205

#define IDR_PIECE_BP 206
#define IDR_PIECE_BN 207
#define IDR_PIECE_BB 208
#define IDR_PIECE_BR 209
#define IDR_PIECE_BQ 210
#define IDR_PIECE_BK 211
