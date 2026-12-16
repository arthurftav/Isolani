#pragma once

// ---------------------------------------------------------------------------
// Isolani - board representation.
//
// The position is stored redundantly in three ways:
//
//   * by_type_[pt]   - all pieces of a type, regardless of color
//   * by_color_[c]   - all pieces of a color, regardless of type
//   * board_[s]      - the piece standing on a square (or Piece::None)
//
// The redundancy is what move generation wants (set-wise tests per type) but
// it has to be kept consistent, so every mutation goes through add_piece() and
// remove_piece().
//
// make_move()/unmake_move() are a pair: every make pushes a StateInfo holding
// the information that cannot be recomputed from the board (castling rights,
// en passant square, captured piece and clocks) onto a stack, and every unmake
// pops it.  The board itself is restored by inverting the move, which keeps the
// hot path branch-light and the state stack tiny.
//
// make_move() assumes a *pseudo-legal* move: right side, a piece on the origin
// square, and an empty or enemy square at the destination.  Legality (king
// safety) is the move generator's job; perft deliberately calls make_move()
// on moves that may leave the king in check.
//
// The Zobrist key is part of the position too.  It is updated incrementally by
// make_move()/unmake_move() (pieces, castling rights, en passant file and side
// to move) and recomputed from scratch by set_fen(); zobrist::compute_key()
// must always agree with it.
// ---------------------------------------------------------------------------

#include "bitboard.hpp"
#include "nnue.hpp"
#include "types.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace uc {

// ---------------------------------------------------------------------------
// Castling rights
// ---------------------------------------------------------------------------
//
// A 4-bit mask so that "lose the right because a rook moved or was captured"
// is a single AND-NOT with castling_mask(square).

enum class CastlingRights : std::uint8_t {
    None = 0,
    WhiteKingSide = 1,
    WhiteQueenSide = 2,
    BlackKingSide = 4,
    BlackQueenSide = 8,
};

inline constexpr int CASTLING_RIGHTS_NB = 4;

constexpr CastlingRights operator|(CastlingRights a, CastlingRights b) noexcept {
    return static_cast<CastlingRights>(static_cast<std::uint8_t>(a) |
                                       static_cast<std::uint8_t>(b));
}

constexpr CastlingRights operator&(CastlingRights a, CastlingRights b) noexcept {
    return static_cast<CastlingRights>(static_cast<std::uint8_t>(a) &
                                       static_cast<std::uint8_t>(b));
}

constexpr CastlingRights operator~(CastlingRights a) noexcept {
    return static_cast<CastlingRights>(static_cast<std::uint8_t>(~static_cast<std::uint8_t>(a)) &
                                       0x0Fu);
}

constexpr CastlingRights& operator|=(CastlingRights& a, CastlingRights b) noexcept {
    return a = a | b;
}

constexpr CastlingRights& operator&=(CastlingRights& a, CastlingRights b) noexcept {
    return a = a & b;
}

/// True when any of the flags in `flag` is set in `set`.
constexpr bool has(CastlingRights set, CastlingRights flag) noexcept {
    return (static_cast<std::uint8_t>(set) & static_cast<std::uint8_t>(flag)) != 0;
}

/// Rights that disappear when a piece moves from or to `s`.
constexpr CastlingRights castling_mask(Square s) noexcept {
    switch (s) {
        case Square::E1: return CastlingRights::WhiteKingSide | CastlingRights::WhiteQueenSide;
        case Square::H1: return CastlingRights::WhiteKingSide;
        case Square::A1: return CastlingRights::WhiteQueenSide;
        case Square::E8: return CastlingRights::BlackKingSide | CastlingRights::BlackQueenSide;
        case Square::H8: return CastlingRights::BlackKingSide;
        case Square::A8: return CastlingRights::BlackQueenSide;
        default: break;
    }
    return CastlingRights::None;
}

// ---------------------------------------------------------------------------
// Irreversible state
// ---------------------------------------------------------------------------

/// The part of the position that make_move() destroys and unmake_move() must
/// restore verbatim.  Twelve bytes, so pushing/popping it is cheap.
struct StateInfo {
    CastlingRights castling = CastlingRights::None;
    Square ep_square = Square::None;
    Piece captured = Piece::None;
    int halfmove_clock = 0;
    int fullmove_number = 1;
};

// ---------------------------------------------------------------------------
// Board
// ---------------------------------------------------------------------------

class Board {
public:
    /// An empty board with White to move.  Mostly useful for tests; a real
    /// position comes from set_fen().
    Board() noexcept;

    // --- position setup --------------------------------------------------

    /// Load `fen`.  Returns false (leaving the board untouched) when the FEN is
    /// malformed or describes a position that cannot be played from: wrong
    /// board size, missing/duplicated kings, pawns on the first or last rank,
    /// castling rights without king and rook on their home squares, or an en
    /// passant square that does not match the side to move.
    bool set_fen(std::string_view fen);

    /// The current position in FEN.  Faithful round trip: parsing the output
    /// and exporting it again gives the same string, including a non-"-" en
    /// passant square after any double pawn push.
    std::string get_fen() const;

    // --- position queries ------------------------------------------------

    Piece piece_on(Square s) const { return board_[static_cast<int>(s)]; }

    /// All pieces of `pt`, both colors.
    Bitboard pieces(PieceType pt) const { return by_type_[static_cast<int>(pt)]; }

    Bitboard pieces(Color c, PieceType pt) const {
        return by_color_[static_cast<int>(c)] & by_type_[static_cast<int>(pt)];
    }

    /// All pieces of `c`.
    Bitboard pieces(Color c) const { return by_color_[static_cast<int>(c)]; }

    /// True if `c` has at least one knight, bishop, rook or queen.
    bool has_non_pawn_material(Color c) const {
        return (pieces(c) & ~(pieces(PieceType::Pawn) | pieces(PieceType::King))) != 0;
    }

    Bitboard occupancy() const { return by_color_[0] | by_color_[1]; }

    /// Requires the corresponding king to be on the board.
    Square king_square(Color c) const { return lsb(pieces(c, PieceType::King)); }

    Color side_to_move() const { return side_; }
    CastlingRights castling_rights() const { return castling_; }
    Square ep_square() const { return ep_; }
    int halfmove_clock() const { return halfmove_; }
    int fullmove_number() const { return fullmove_; }

    /// Number of moves made since the FEN was loaded (depth of the state stack).
    int ply() const { return static_cast<int>(history_.size()); }

    /// Zobrist key of the position.  Maintained incrementally by
    /// make_move()/unmake_move(); zobrist::compute_key() recomputes it from
    /// scratch and must always agree.
    std::uint64_t key() const { return key_; }

    /// NNUE accumulator for the current position, refreshed after a network
    /// change before it is returned.
    const nnue::Accumulator& current_accumulator() const noexcept;

    // --- attacks ---------------------------------------------------------

    /// Is `s` attacked by any piece of color `by`?  Sliding attacks are
    /// computed with the full occupancy, so a pinned piece still "attacks"
    /// squares behind it - which is exactly what legality checking wants.
    bool is_square_attacked(Square s, Color by) const;

    /// Is `c`'s king attacked by the opposite side?
    bool in_check(Color c) const {
        return is_square_attacked(king_square(c), ~c);
    }

    /// Is the side to move in check?
    bool in_check() const { return in_check(side_); }

    /// Static Exchange Evaluation: true if the exchange on `m.to()` yields at
    /// least `threshold` centipawns for the side to move.
    bool see_ge(Move m, int threshold = 0) const noexcept;

    // --- making moves ----------------------------------------------------

    void make_move(Move m);
    void unmake_move(Move m);
    void make_null_move();
    void unmake_null_move();

    /// Reset to an empty board (no kings).  Used by set_fen().
    void clear();

private:
    bool parse_fen(std::string_view fen);

    void add_piece(Piece p, Square s);
    void remove_piece(Square s);
    void ensure_accumulator_current() const noexcept;

    /// XORs the position-level key contributions (castling rights, en passant
    /// and side to move) for the *current* values.  Called once before and once
    /// after the position changes, which works because XOR is its own inverse.
    void xor_state_key() noexcept;

    std::array<Bitboard, PIECE_TYPE_NB> by_type_{};
    std::array<Bitboard, COLOR_NB> by_color_{};
    std::array<Piece, SQUARE_NB> board_{};

    Color side_ = Color::White;
    CastlingRights castling_ = CastlingRights::None;
    Square ep_ = Square::None;
    int halfmove_ = 0;
    int fullmove_ = 1;

    std::uint64_t key_ = 0;

    std::vector<StateInfo> history_;
    mutable std::vector<nnue::Accumulator> acc_stack_;
    mutable std::vector<std::uint64_t> acc_generations_;
    int acc_ply_ = 0;
};

}  // namespace uc
