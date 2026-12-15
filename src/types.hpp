#pragma once

// ---------------------------------------------------------------------------
// Ultrachess - core value types.
//
// This header is deliberately dependency free: it knows about squares, files,
// ranks, colors, pieces and moves, and nothing else.  Board state, move
// generation and search are built on top of it, and tests can include it
// without pulling in the rest of the engine.
//
// Square numbering uses the standard little-endian rank-file mapping:
//
//     A1 = 0, B1 = 1, ..., H1 = 7, A2 = 8, ..., H8 = 63
//
// so file = square & 7 and rank = square >> 3.  The consequence is that a
// left shift moves towards *higher* ranks (north), which is what all the
// shift helpers in bitboard.hpp assume.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <string>
#include <string_view>

namespace uc {

/// A set of squares, one bit per square.  Bit `n` is set iff square `n` is.
using Bitboard = std::uint64_t;

/// Upper bound on the number of legal moves in any position (the true maximum
/// is 218).  Used to size fixed move buffers so that move generation never
/// allocates.
inline constexpr int MAX_MOVES = 256;

/// Upper bound on search depth / ply.  Not used yet, but every engine needs it.
inline constexpr int MAX_PLY = 128;

// ---------------------------------------------------------------------------
// Color
// ---------------------------------------------------------------------------

enum class Color : std::uint8_t {
    White = 0,
    Black = 1,
    None = 2
};

inline constexpr int COLOR_NB = 2;

/// Opposite color.  Only meaningful for White/Black (None is not a color).
constexpr Color operator~(Color c) noexcept {
    return static_cast<Color>(static_cast<std::uint8_t>(c) ^ 1u);
}

constexpr bool is_ok(Color c) noexcept {
    return static_cast<std::uint8_t>(c) < COLOR_NB;
}

// ---------------------------------------------------------------------------
// File / Rank
// ---------------------------------------------------------------------------

enum class File : std::uint8_t { A, B, C, D, E, F, G, H, None = 8 };
enum class Rank : std::uint8_t { R1, R2, R3, R4, R5, R6, R7, R8, None = 8 };

inline constexpr int FILE_NB = 8;
inline constexpr int RANK_NB = 8;

constexpr char file_char(File f) noexcept {
    return static_cast<char>('a' + static_cast<int>(f));
}

constexpr char rank_char(Rank r) noexcept {
    return static_cast<char>('1' + static_cast<int>(r));
}

// ---------------------------------------------------------------------------
// Square
// ---------------------------------------------------------------------------

enum class Square : std::uint8_t {
    A1, B1, C1, D1, E1, F1, G1, H1,
    A2, B2, C2, D2, E2, F2, G2, H2,
    A3, B3, C3, D3, E3, F3, G3, H3,
    A4, B4, C4, D4, E4, F4, G4, H4,
    A5, B5, C5, D5, E5, F5, G5, H5,
    A6, B6, C6, D6, E6, F6, G6, H6,
    A7, B7, C7, D7, E7, F7, G7, H7,
    A8, B8, C8, D8, E8, F8, G8, H8,
    None = 64
};

inline constexpr int SQUARE_NB = 64;

constexpr File file_of(Square s) noexcept {
    return static_cast<File>(static_cast<int>(s) & 7);
}

constexpr Rank rank_of(Square s) noexcept {
    return static_cast<Rank>(static_cast<int>(s) >> 3);
}

constexpr Square make_square(File f, Rank r) noexcept {
    return static_cast<Square>((static_cast<int>(r) << 3) | static_cast<int>(f));
}

constexpr bool is_ok(Square s) noexcept {
    return static_cast<int>(s) < SQUARE_NB;
}

/// Mirror a square vertically (A1 <-> A8), used to flip perspective.
constexpr Square flip_rank(Square s) noexcept {
    return static_cast<Square>(static_cast<int>(s) ^ 56);
}

/// Mirror a square horizontally (A1 <-> H1).
constexpr Square flip_file(Square s) noexcept {
    return static_cast<Square>(static_cast<int>(s) ^ 7);
}

/// Square as seen from `c`'s side of the board.  For Black this mirrors ranks,
/// so rank 1 becomes Black's back rank and pawn pushes stay "positive".
constexpr Square relative_square(Color c, Square s) noexcept {
    return c == Color::White ? s : flip_rank(s);
}

constexpr Rank relative_rank(Color c, Rank r) noexcept {
    return c == Color::White ? r : static_cast<Rank>(static_cast<int>(r) ^ 7);
}

/// "e4"-style name.  Returns "-" for Square::None.
inline std::string square_name(Square s) {
    if (!is_ok(s)) return "-";
    std::string out(2, ' ');
    out[0] = file_char(file_of(s));
    out[1] = rank_char(rank_of(s));
    return out;
}

/// Parse "e4" (case insensitive).  Returns Square::None on malformed input.
inline Square parse_square(std::string_view text) noexcept {
    if (text.size() != 2) return Square::None;

    int f = text[0] >= 'A' && text[0] <= 'H' ? text[0] - 'A' : text[0] - 'a';
    int r = text[1] - '1';

    if (f < 0 || f > 7 || r < 0 || r > 7) return Square::None;
    return make_square(static_cast<File>(f), static_cast<Rank>(r));
}

// ---------------------------------------------------------------------------
// Piece type
// ---------------------------------------------------------------------------

/// Order matters: Knight..Queen are contiguous so that a promotion can be
/// encoded in two bits as `type - Knight`.
enum class PieceType : std::uint8_t {
    None = 0,
    Pawn = 1,
    Knight = 2,
    Bishop = 3,
    Rook = 4,
    Queen = 5,
    King = 6
};

inline constexpr int PIECE_TYPE_NB = 7;

constexpr bool is_ok(PieceType pt) noexcept {
    return pt >= PieceType::Pawn && pt <= PieceType::King;
}

/// Lower case piece letter, '.' for None.
constexpr char piece_type_char(PieceType pt) noexcept {
    switch (pt) {
        case PieceType::Pawn:   return 'p';
        case PieceType::Knight: return 'n';
        case PieceType::Bishop: return 'b';
        case PieceType::Rook:   return 'r';
        case PieceType::Queen:  return 'q';
        case PieceType::King:   return 'k';
        case PieceType::None:   break;
    }
    return '.';
}

/// Parse a piece letter ("PNBRQK", case insensitive).  None on failure.
constexpr PieceType piece_type_from_char(char c) noexcept {
    switch (c) {
        case 'p': case 'P': return PieceType::Pawn;
        case 'n': case 'N': return PieceType::Knight;
        case 'b': case 'B': return PieceType::Bishop;
        case 'r': case 'R': return PieceType::Rook;
        case 'q': case 'Q': return PieceType::Queen;
        case 'k': case 'K': return PieceType::King;
        default: break;
    }
    return PieceType::None;
}

// ---------------------------------------------------------------------------
// Piece (color + type)
// ---------------------------------------------------------------------------

/// Encoded as `color * 6 + (type - Pawn)`, so `Piece::WhitePawn == 0` and
/// `Piece::BlackKing == 11`.  Handy for `Piece`-indexed tables.
enum class Piece : std::uint8_t {
    WhitePawn = 0, WhiteKnight, WhiteBishop, WhiteRook, WhiteQueen, WhiteKing,
    BlackPawn,     BlackKnight, BlackBishop, BlackRook, BlackQueen, BlackKing,
    None = 12
};

inline constexpr int PIECE_NB = 13;
inline constexpr int PIECE_COUNT = 12;

constexpr Piece make_piece(Color c, PieceType pt) noexcept {
    if (c == Color::None || pt == PieceType::None) return Piece::None;
    return static_cast<Piece>(static_cast<int>(c) * 6 + static_cast<int>(pt) - 1);
}

constexpr PieceType type_of(Piece p) noexcept {
    if (p == Piece::None) return PieceType::None;
    return static_cast<PieceType>(static_cast<int>(p) % 6 + 1);
}

constexpr Color color_of(Piece p) noexcept {
    if (p == Piece::None) return Color::None;
    return static_cast<Color>(static_cast<int>(p) / 6);
}

constexpr bool is_ok(Piece p) noexcept {
    return static_cast<int>(p) < PIECE_COUNT;
}

// ---------------------------------------------------------------------------
// Move
// ---------------------------------------------------------------------------
//
// A move is packed into 16 bits so that move lists are cheap to copy and sort:
//
//   bits  0..5   origin square
//   bits  6..11  destination square
//   bits 12..13  promotion piece (0 = knight, 1 = bishop, 2 = rook, 3 = queen),
//                only meaningful when the flag is Promotion
//   bits 14..15  flag
//
// Whether a move is a capture, a double pawn push or gives check is *not*
// stored: that is board-dependent information, derived by the board/movegen.
// ---------------------------------------------------------------------------

enum class MoveFlag : std::uint16_t {
    Normal = 0,
    Promotion = 1,
    EnPassant = 2,
    Castling = 3
};

class Move {
public:
    /// The "no move" value, used to terminate move lists.
    constexpr Move() noexcept = default;

    constexpr Move(Square from, Square to,
                   MoveFlag flag = MoveFlag::Normal,
                   PieceType promotion = PieceType::None) noexcept
        : data_(encode(from, to, flag, promotion)) {}

    static constexpr Move from_raw(std::uint16_t raw) noexcept { return Move(raw); }

    static constexpr Move none() noexcept { return Move(std::uint16_t{0}); }

    /// A "null move": same encoding trick as Stockfish (from == to == b1), so
    /// it never collides with `none()` and still fails `is_ok()`.
    static constexpr Move null() noexcept { return Move(std::uint16_t{65}); }

    constexpr Square from() const noexcept { return static_cast<Square>(data_ & 0x3Fu); }

    constexpr Square to() const noexcept {
        return static_cast<Square>((data_ >> 6) & 0x3Fu);
    }

    constexpr MoveFlag flag() const noexcept {
        return static_cast<MoveFlag>(data_ >> 14);
    }

    constexpr PieceType promotion_type() const noexcept {
        return is_promotion()
                   ? static_cast<PieceType>(((data_ >> 12) & 0x3u) + 2u)
                   : PieceType::None;
    }

    constexpr bool is_none() const noexcept { return data_ == 0; }
    constexpr bool is_null() const noexcept { return data_ == 65; }
    constexpr bool is_ok() const noexcept { return !is_none() && !is_null(); }
    constexpr bool is_promotion() const noexcept { return flag() == MoveFlag::Promotion; }
    constexpr bool is_en_passant() const noexcept { return flag() == MoveFlag::EnPassant; }
    constexpr bool is_castling() const noexcept { return flag() == MoveFlag::Castling; }

    /// True when the move jumps exactly two ranks straight up or down.  This is
    /// a purely geometric test (a rook's a1a3 satisfies it too); callers that
    /// care about en passant must know the moving piece is a pawn.
    constexpr bool is_double_push() const noexcept {
        const int delta = static_cast<int>(to()) - static_cast<int>(from());
        return flag() == MoveFlag::Normal && (delta == 16 || delta == -16);
    }

    constexpr std::uint16_t raw() const noexcept { return data_; }

    constexpr bool operator==(const Move& other) const noexcept = default;

    friend constexpr bool operator==(const Move& m, std::uint16_t raw) noexcept {
        return m.data_ == raw;
    }

private:
    explicit constexpr Move(std::uint16_t raw) noexcept : data_(raw) {}

    static constexpr std::uint16_t encode(Square from, Square to, MoveFlag flag,
                                          PieceType promotion) noexcept {
        const auto promo_bits = promotion == PieceType::None
                                    ? std::uint16_t{0}
                                    : static_cast<std::uint16_t>(
                                          static_cast<int>(promotion) - 2);

        return static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(from) & 0x3Fu) |
            ((static_cast<std::uint16_t>(to) & 0x3Fu) << 6) |
            ((promo_bits & 0x3u) << 12) |
            ((static_cast<std::uint16_t>(flag) & 0x3u) << 14));
    }

    std::uint16_t data_ = 0;
};

/// Long algebraic notation without the piece letter, e.g. "e2e4", "e7e8q",
/// "e1g1" (castling is spelled as the king's move).  "-" for none/null.
inline std::string to_uci(Move m) {
    if (!m.is_ok()) return "-";

    std::string out = square_name(m.from()) + square_name(m.to());
    if (m.is_promotion()) out += piece_type_char(m.promotion_type());
    return out;
}

}  // namespace uc
