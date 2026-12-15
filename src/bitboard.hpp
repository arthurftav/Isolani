#pragma once

// ---------------------------------------------------------------------------
// Ultrachess - bitboard primitives.
//
// Everything here works on the `Bitboard = uint64_t` type from types.hpp and
// on the A1 = bit 0 convention.
//
// All attack sets are produced from tables that are built at compile time
// (constexpr) inside bitboard.cpp, so there is no runtime initialisation and
// no global constructor order to worry about.
//
// ---------------------------------------------------------------------------
// Sliding attacks use O(1) plain Magic Bitboards:
//
//   attack = entry.attacks[((occupied & entry.mask) * entry.magic) >> entry.shift]
//
// The tables are populated and verified against the reference ray generator on
// startup in bitboard.cpp, with inline lookup here for maximum NPS.
// ---------------------------------------------------------------------------

#include "types.hpp"

#include <array>
#include <bit>
#include <cassert>
#include <string>

namespace uc {

// ---------------------------------------------------------------------------
// Masks
// ---------------------------------------------------------------------------

inline constexpr Bitboard BB_EMPTY = 0;
inline constexpr Bitboard BB_ALL = ~Bitboard{0};

inline constexpr Bitboard FILE_A_BB = 0x0101010101010101ULL;
inline constexpr Bitboard FILE_B_BB = 0x0202020202020202ULL;
inline constexpr Bitboard FILE_C_BB = 0x0404040404040404ULL;
inline constexpr Bitboard FILE_D_BB = 0x0808080808080808ULL;
inline constexpr Bitboard FILE_E_BB = 0x1010101010101010ULL;
inline constexpr Bitboard FILE_F_BB = 0x2020202020202020ULL;
inline constexpr Bitboard FILE_G_BB = 0x4040404040404040ULL;
inline constexpr Bitboard FILE_H_BB = 0x8080808080808080ULL;

inline constexpr Bitboard RANK_1_BB = 0x00000000000000FFULL;
inline constexpr Bitboard RANK_2_BB = 0x000000000000FF00ULL;
inline constexpr Bitboard RANK_3_BB = 0x0000000000FF0000ULL;
inline constexpr Bitboard RANK_4_BB = 0x00000000FF000000ULL;
inline constexpr Bitboard RANK_5_BB = 0x000000FF00000000ULL;
inline constexpr Bitboard RANK_6_BB = 0x0000FF0000000000ULL;
inline constexpr Bitboard RANK_7_BB = 0x00FF000000000000ULL;
inline constexpr Bitboard RANK_8_BB = 0xFF00000000000000ULL;

inline constexpr Bitboard DARK_SQUARES_BB = 0xAA55AA55AA55AA55ULL;
inline constexpr Bitboard LIGHT_SQUARES_BB = ~DARK_SQUARES_BB;

// ---------------------------------------------------------------------------
// Square <-> bitboard
// ---------------------------------------------------------------------------

constexpr Bitboard square_bb(Square s) noexcept {
    return Bitboard{1} << static_cast<int>(s);
}

constexpr Bitboard file_bb(File f) noexcept {
    return FILE_A_BB << static_cast<int>(f);
}

constexpr Bitboard rank_bb(Rank r) noexcept {
    return RANK_1_BB << (8 * static_cast<int>(r));
}

constexpr Bitboard file_bb(Square s) noexcept {
    return file_bb(file_of(s));
}

constexpr Bitboard rank_bb(Square s) noexcept {
    return rank_bb(rank_of(s));
}

// ---------------------------------------------------------------------------
// Single-bit operations
// ---------------------------------------------------------------------------

constexpr bool test_bit(Bitboard b, Square s) noexcept {
    return (b & square_bb(s)) != 0;
}

constexpr Bitboard set_bit(Bitboard b, Square s) noexcept {
    return b | square_bb(s);
}

constexpr Bitboard clear_bit(Bitboard b, Square s) noexcept {
    return b & ~square_bb(s);
}

constexpr Bitboard toggle_bit(Bitboard b, Square s) noexcept {
    return b ^ square_bb(s);
}

/// Number of set bits.
constexpr int popcount(Bitboard b) noexcept {
    return std::popcount(b);
}

/// Index of the least significant set bit.  Requires b != 0.
constexpr Square lsb(Bitboard b) noexcept {
    assert(b != 0);
    return static_cast<Square>(std::countr_zero(b));
}

/// Index of the most significant set bit.  Requires b != 0.
constexpr Square msb(Bitboard b) noexcept {
    assert(b != 0);
    return static_cast<Square>(63 - std::countl_zero(b));
}

/// Remove and return the least significant set bit.  Requires b != 0.
constexpr Square pop_lsb(Bitboard& b) noexcept {
    const Square s = lsb(b);
    b &= b - 1;
    return s;
}

constexpr bool more_than_one(Bitboard b) noexcept {
    return (b & (b - 1)) != 0;
}

// ---------------------------------------------------------------------------
// Directional shifts
// ---------------------------------------------------------------------------
//
// Shifting the whole board by one step can wrap around the edges, so every
// non-vertical direction masks the source files first.

enum class Direction : int {
    North = 8,
    South = -8,
    East = 1,
    West = -1,
    NorthEast = 9,
    NorthWest = 7,
    SouthEast = -7,
    SouthWest = -9
};

template <Direction D>
constexpr Bitboard shift(Bitboard b) noexcept {
    constexpr int d = static_cast<int>(D);
    if constexpr (d == 8)        return b << 8;
    else if constexpr (d == -8)  return b >> 8;
    else if constexpr (d == 1)   return (b & ~FILE_H_BB) << 1;
    else if constexpr (d == -1)  return (b & ~FILE_A_BB) >> 1;
    else if constexpr (d == 9)   return (b & ~FILE_H_BB) << 9;
    else if constexpr (d == 7)   return (b & ~FILE_A_BB) << 7;
    // South-east is (+1 file, -1 rank), index -7: a piece on file H would wrap
    // to file A, so file H is masked out.  South-west is the mirror image.
    else if constexpr (d == -7)  return (b & ~FILE_H_BB) >> 7;
    else if constexpr (d == -9)  return (b & ~FILE_A_BB) >> 9;
    else                         return BB_EMPTY;
}

// ---------------------------------------------------------------------------
// Precomputed attack tables
// ---------------------------------------------------------------------------

/// Squares a pawn of color `c` on `s` attacks (empty on the back rank).
Bitboard pawn_attacks(Color c, Square s) noexcept;

/// Set-wise version: all squares attacked by any pawn of color `c`.
Bitboard pawn_attacks(Color c, Bitboard pawns) noexcept;

Bitboard knight_attacks(Square s) noexcept;
Bitboard king_attacks(Square s) noexcept;

namespace detail {

struct MagicEntry {
    Bitboard mask = 0;
    Bitboard magic = 0;
    const Bitboard* attacks = nullptr;
    int shift = 64;
};

extern std::array<MagicEntry, SQUARE_NB> BISHOP_MAGICS;
extern std::array<MagicEntry, SQUARE_NB> ROOK_MAGICS;

}  // namespace detail

/// Sliding attacks for `s` given the full occupancy (own pieces included).
inline Bitboard bishop_attacks(Square s, Bitboard occupied) noexcept {
    const detail::MagicEntry& m = detail::BISHOP_MAGICS[static_cast<int>(s)];
    return m.attacks[((occupied & m.mask) * m.magic) >> m.shift];
}

inline Bitboard rook_attacks(Square s, Bitboard occupied) noexcept {
    const detail::MagicEntry& m = detail::ROOK_MAGICS[static_cast<int>(s)];
    return m.attacks[((occupied & m.mask) * m.magic) >> m.shift];
}

inline Bitboard queen_attacks(Square s, Bitboard occupied) noexcept {
    return rook_attacks(s, occupied) | bishop_attacks(s, occupied);
}

/// Reference ray-based sliding attacks, kept for validating the magic tables.
Bitboard bishop_attacks_ref(Square s, Bitboard occupied) noexcept;
Bitboard rook_attacks_ref(Square s, Bitboard occupied) noexcept;

/// Dispatch on piece type.  Pawns need a color, so they are not handled here
/// (returns BB_EMPTY); use pawn_attacks() for them.
Bitboard attacks_bb(PieceType pt, Square s, Bitboard occupied) noexcept;

/// Squares strictly between `a` and `b`, or BB_EMPTY when they are not on a
/// common rank, file or diagonal.
Bitboard between_bb(Square a, Square b) noexcept;

/// The complete rank/file/diagonal through `a` and `b`, or BB_EMPTY when they
/// are not aligned.  line_bb(a, a) is BB_EMPTY by definition.
Bitboard line_bb(Square a, Square b) noexcept;

/// True when `a`, `b` and `c` share a line.  Requires a != b.
bool aligned(Square a, Square b, Square c) noexcept;

/// Human readable board, rank 8 at the top, for debugging and test output.
std::string bitboard_to_string(Bitboard b);

}  // namespace uc
