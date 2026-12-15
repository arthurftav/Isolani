#include "zobrist.hpp"

#include "board.hpp"

namespace uc::zobrist {

std::uint64_t compute_key(const Board& board) noexcept {
    std::uint64_t key = 0;

    for (int index = 0; index < SQUARE_NB; ++index) {
        const Square s = static_cast<Square>(index);
        const Piece p = board.piece_on(s);
        if (p != Piece::None) key ^= piece(p, s);
    }

    if (board.castling_rights() != CastlingRights::None) {
        key ^= castling(static_cast<int>(board.castling_rights()));
    }

    if (board.ep_square() != Square::None) key ^= en_passant(file_of(board.ep_square()));

    if (board.side_to_move() == Color::Black) key ^= side();

    return key;
}

}  // namespace uc::zobrist
