#pragma once

// ---------------------------------------------------------------------------
// Ultrachess - Zobrist hashing.
//
// The key of a position is the XOR of independent contributions:
//
//   * one random key per (piece, square)
//   * one key per castling-rights mask (16 combinations), so that losing a
//     right changes the key even when no piece moves
//   * one key per en passant *file* (the rank is implied by the side to move)
//   * one key for Black to move
//
// Nothing else is hashed: the clocks and the fullmove number are not part of
// the position's identity, which is exactly what transposition tables and
// repetition detection want.
//
// The tables come from a fixed-seed SplitMix64 stream generated at compile
// time.  Deterministic across builds, platforms and runs, with no runtime
// initialisation and therefore no static initialisation order to get wrong.
// make_move()/unmake_move() maintain the key incrementally; compute_key()
// rebuilds it from scratch and is what the tests compare against.
// ---------------------------------------------------------------------------

#include "types.hpp"

namespace uc {

class Board;

namespace zobrist {

namespace detail {

/// SplitMix64: tiny, well-distributed, and trivially constexpr.
constexpr std::uint64_t next(std::uint64_t& state) noexcept {
    state += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

struct Tables {
    std::uint64_t piece[PIECE_COUNT][SQUARE_NB]{};
    std::uint64_t castling[16]{};
    std::uint64_t ep_file[FILE_NB]{};
    std::uint64_t side{};
};

consteval Tables make() noexcept {
    Tables tables{};
    std::uint64_t state = 0x0DDB1A5E5BAD5EEDULL;

    for (auto& by_square : tables.piece) {
        for (auto& key : by_square) key = next(state);
    }
    for (auto& key : tables.castling) key = next(state);
    for (auto& key : tables.ep_file) key = next(state);
    tables.side = next(state);

    return tables;
}

}  // namespace detail

inline constexpr detail::Tables TABLES = detail::make();

/// Key contribution of `p` standing on `s`.  Requires a real piece.
constexpr std::uint64_t piece(Piece p, Square s) noexcept {
    return TABLES.piece[static_cast<int>(p)][static_cast<int>(s)];
}

/// Key contribution of a castling-rights mask (only the low four bits count).
/// An empty mask contributes nothing, so callers can XOR it unconditionally.
constexpr std::uint64_t castling(int rights) noexcept {
    const unsigned mask = static_cast<unsigned>(rights) & 0x0Fu;
    return mask == 0 ? 0 : TABLES.castling[mask];
}

/// Key contribution of an en passant square on `f`.
constexpr std::uint64_t en_passant(File f) noexcept {
    return TABLES.ep_file[static_cast<int>(f)];
}

/// Key contribution of Black being the side to move.
constexpr std::uint64_t side() noexcept { return TABLES.side; }

/// The key of `board`, computed from scratch.  Always equals the incremental
/// key that make_move()/unmake_move() maintain.
std::uint64_t compute_key(const Board& board) noexcept;

}  // namespace zobrist
}  // namespace uc
