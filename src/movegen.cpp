#include "movegen.hpp"

#include <array>

namespace uc {
namespace {

constexpr std::array<PieceType, 4> PROMOTION_TYPES = {
    PieceType::Queen, PieceType::Rook, PieceType::Bishop, PieceType::Knight};

constexpr Rank promotion_rank(Color c) noexcept {
    return c == Color::White ? Rank::R8 : Rank::R1;
}

constexpr Rank double_push_rank(Color c) noexcept {
    return c == Color::White ? Rank::R2 : Rank::R7;
}

constexpr int push_offset(Color c) noexcept {
    return c == Color::White ? 8 : -8;
}

}  // namespace

// ---------------------------------------------------------------------------
// Pseudo-legal generation
// ---------------------------------------------------------------------------

void generate_pseudo_legal(const Board& board, MoveList& out) {
    const Color us = board.side_to_move();
    const Color them = ~us;

    const Bitboard occ = board.occupancy();
    const Bitboard own = board.pieces(us);
    const Bitboard enemy = board.pieces(them);
    const Bitboard targets = ~own;

    const auto emit = [&out](Square from, Bitboard to) {
        while (to) out.push(Move(from, pop_lsb(to)));
    };

    const auto emit_promotions = [&out](Square from, Square to) {
        for (const PieceType pt : PROMOTION_TYPES) {
            out.push(Move(from, to, MoveFlag::Promotion, pt));
        }
    };

    // --- pawns ------------------------------------------------------------
    Bitboard pawns = board.pieces(us, PieceType::Pawn);
    const Rank promo_rank = promotion_rank(us);
    const Rank home_rank = double_push_rank(us);
    const int up = push_offset(us);

    while (pawns) {
        const Square from = pop_lsb(pawns);
        const int one_index = static_cast<int>(from) + up;
        const Square one = static_cast<Square>(one_index);

        // A pawn can never stand on rank 1 or 8 (set_fen rejects it), so the
        // single push target is always on the board.
        if (board.piece_on(one) == Piece::None) {
            if (rank_of(one) == promo_rank) {
                emit_promotions(from, one);
            } else {
                out.push(Move(from, one));

                if (rank_of(from) == home_rank) {
                    const Square two = static_cast<Square>(one_index + up);
                    if (board.piece_on(two) == Piece::None) out.push(Move(from, two));
                }
            }
        }

        Bitboard captures = pawn_attacks(us, from) & enemy;
        while (captures) {
            const Square to = pop_lsb(captures);
            if (rank_of(to) == promo_rank) {
                emit_promotions(from, to);
            } else {
                out.push(Move(from, to));
            }
        }

        // The en passant target is empty, so it is never part of `enemy`.
        const Square ep = board.ep_square();
        if (ep != Square::None && (pawn_attacks(us, from) & square_bb(ep)) != 0) {
            out.push(Move(from, ep, MoveFlag::EnPassant));
        }
    }

    // --- knights ----------------------------------------------------------
    Bitboard knights = board.pieces(us, PieceType::Knight);
    while (knights) {
        const Square from = pop_lsb(knights);
        emit(from, knight_attacks(from) & targets);
    }

    // --- sliders ----------------------------------------------------------
    Bitboard bishops = board.pieces(us, PieceType::Bishop);
    while (bishops) {
        const Square from = pop_lsb(bishops);
        emit(from, bishop_attacks(from, occ) & targets);
    }

    Bitboard rooks = board.pieces(us, PieceType::Rook);
    while (rooks) {
        const Square from = pop_lsb(rooks);
        emit(from, rook_attacks(from, occ) & targets);
    }

    Bitboard queens = board.pieces(us, PieceType::Queen);
    while (queens) {
        const Square from = pop_lsb(queens);
        emit(from, queen_attacks(from, occ) & targets);
    }

    // --- king -------------------------------------------------------------
    const Square king = board.king_square(us);
    emit(king, king_attacks(king) & targets);

    // Castling.  The king may not start in, cross or land on an attacked
    // square, and the squares between king and rook must be empty.
    //
    // Testing with the current occupancy is correct here: any slider that would
    // attack the transit square through the king's origin square is already
    // attacking the origin square itself, so the "king not in check" test
    // catches it.
    const CastlingRights rights = board.castling_rights();
    const auto attacked = [&board, them](Square s) {
        return board.is_square_attacked(s, them);
    };

    const Square king_home = us == Color::White ? Square::E1 : Square::E8;
    const Square castle_kingside = us == Color::White ? Square::G1 : Square::G8;
    const Square castle_queenside = us == Color::White ? Square::C1 : Square::C8;
    const Square kingside_transit = us == Color::White ? Square::F1 : Square::F8;
    const Square queenside_transit = us == Color::White ? Square::D1 : Square::D8;

    const CastlingRights kingside_right = us == Color::White ? CastlingRights::WhiteKingSide
                                                             : CastlingRights::BlackKingSide;
    const CastlingRights queenside_right = us == Color::White ? CastlingRights::WhiteQueenSide
                                                              : CastlingRights::BlackQueenSide;

    if (has(rights, kingside_right) &&
        (occ & (square_bb(kingside_transit) | square_bb(castle_kingside))) == 0 &&
        !attacked(king_home) && !attacked(kingside_transit) && !attacked(castle_kingside)) {
        out.push(Move(king_home, castle_kingside, MoveFlag::Castling));
    }

    if (has(rights, queenside_right)) {
        const Square queenside_rook_side = us == Color::White ? Square::B1 : Square::B8;
        if ((occ & (square_bb(queenside_transit) | square_bb(castle_queenside) |
                    square_bb(queenside_rook_side))) == 0 &&
            !attacked(king_home) && !attacked(queenside_transit) &&
            !attacked(castle_queenside)) {
            out.push(Move(king_home, castle_queenside, MoveFlag::Castling));
        }
    }
}

// ---------------------------------------------------------------------------
// Legal generation
// ---------------------------------------------------------------------------

void generate_legal(Board& board, MoveList& out) {
    MoveList pseudo;
    generate_pseudo_legal(board, pseudo);

    const Color us = board.side_to_move();

    for (std::size_t i = 0; i < pseudo.size(); ++i) {
        const Move m = pseudo[i];
        board.make_move(m);
        if (!board.in_check(us)) out.push(m);
        board.unmake_move(m);
    }
}

}  // namespace uc
