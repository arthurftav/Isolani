#include "eval.hpp"

#include "nnue.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace uc {
namespace {

// ---------------------------------------------------------------------------
// Material
// ---------------------------------------------------------------------------
//
// Indexed by PieceType, so slot 0 (None) is unused.  The endgame values are
// larger for pawns and rooks: a passed pawn and an active rook matter more once
// the board is empty.

constexpr std::array<int, PIECE_TYPE_NB> MATERIAL_MG = {0, 95, 325, 335, 500, 900, 0};
constexpr std::array<int, PIECE_TYPE_NB> MATERIAL_EG = {0, 110, 315, 330, 540, 960, 0};

/// How much each piece type contributes to "how far from the endgame are we".
constexpr std::array<int, PIECE_TYPE_NB> PHASE_WEIGHT = {0, 0, 1, 1, 2, 4, 0};

/// A full set of pieces: 2 knights + 2 bishops + 2 rooks + 2 queens.
constexpr int PHASE_MAX = 2 * 1 + 2 * 1 + 2 * 2 + 2 * 4;

constexpr int BISHOP_PAIR_MG = 25;
constexpr int BISHOP_PAIR_EG = 40;

// ---------------------------------------------------------------------------
// Positional weights (centipawns)
// ---------------------------------------------------------------------------

// Pawn structure
constexpr std::array<int, RANK_NB> PASSED_BONUS_MG = {0, 5, 10, 20, 35, 60, 100, 0};
constexpr std::array<int, RANK_NB> PASSED_BONUS_EG = {0, 10, 20, 35, 60, 100, 160, 0};
constexpr int ISOLATED_PAWN_MG = -12;
constexpr int ISOLATED_PAWN_EG = -18;
constexpr int DOUBLED_PAWN_MG = -12;
constexpr int DOUBLED_PAWN_EG = -20;

// Rooks on open / semi-open files and 7th rank
constexpr int ROOK_OPEN_MG = 22;
constexpr int ROOK_OPEN_EG = 12;
constexpr int ROOK_SEMIOPEN_MG = 12;
constexpr int ROOK_SEMIOPEN_EG = 8;
constexpr int ROOK_SEVENTH_MG = 25;
constexpr int ROOK_SEVENTH_EG = 35;

// Passed-pawn and rook endings
constexpr std::array<int, RANK_NB> CONNECTED_PASSED_EG = {0, 10, 20, 35, 50, 70, 100, 0};
constexpr int PASSED_SUPPORTED_EG = 18;
constexpr int KING_NEAR_PASSED_MG = 8;
constexpr int KING_NEAR_PASSED_EG = 14;
constexpr int KING_FAR_FROM_ENEMY_PASSED_MG = 6;
constexpr int KING_FAR_FROM_ENEMY_PASSED_EG = 12;
constexpr int TARRASCH_ROOK_EG = 28;

// Tempo and central space
constexpr int TEMPO_BONUS = 10;
constexpr int SPACE_BONUS_MG = 3;
constexpr Bitboard CENTER_FILES_BB = FILE_C_BB | FILE_D_BB | FILE_E_BB | FILE_F_BB;
constexpr std::array<Bitboard, COLOR_NB> SPACE_ZONE = {
    CENTER_FILES_BB & (RANK_2_BB | RANK_3_BB | RANK_4_BB),
    CENTER_FILES_BB & (RANK_5_BB | RANK_6_BB | RANK_7_BB),
};

// Mobility (safe squares not occupied by own pawns/king or attacked by enemy pawns)
constexpr std::array<int, PIECE_TYPE_NB> MOBILITY_BONUS_MG = {0, 0, 4, 5, 3, 2, 0};
constexpr std::array<int, PIECE_TYPE_NB> MOBILITY_BONUS_EG = {0, 0, 4, 5, 4, 3, 0};
constexpr std::array<int, PIECE_TYPE_NB> MOBILITY_CENTER = {0, 0, 4, 6, 7, 14, 0};

// King safety (middlegame)
constexpr int SHIELD_CLOSE_BONUS = 14;
constexpr int SHIELD_FAR_BONUS = 4;
constexpr int SHIELD_MISSING_PENALTY = -22;
constexpr int KING_OPEN_FILE_PENALTY = -26;
constexpr int KING_SEMIOPEN_FILE_PENALTY = -15;
constexpr std::array<int, PIECE_TYPE_NB> KING_ATTACK_WEIGHT = {0, 0, 2, 2, 3, 5, 0};

// ---------------------------------------------------------------------------
// Precomputed positional masks
// ---------------------------------------------------------------------------

struct EvalMasks {
    std::array<Bitboard, FILE_NB> adjacent_files{};
    std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> passed_pawn{};
    std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> forward_file{};
    std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> king_zone{};
};

consteval EvalMasks make_eval_masks() noexcept {
    EvalMasks m{};

    for (int f = 0; f < FILE_NB; ++f) {
        Bitboard adj = BB_EMPTY;
        if (f > 0) adj |= file_bb(static_cast<File>(f - 1));
        if (f < 7) adj |= file_bb(static_cast<File>(f + 1));
        m.adjacent_files[static_cast<std::size_t>(f)] = adj;
    }

    for (int sq = 0; sq < SQUARE_NB; ++sq) {
        const Square s = static_cast<Square>(sq);
        const int f = static_cast<int>(file_of(s));
        const int r = static_cast<int>(rank_of(s));
        const Bitboard span_files = file_bb(static_cast<File>(f)) |
                                    m.adjacent_files[static_cast<std::size_t>(f)];

        Bitboard white_ahead = BB_EMPTY;
        for (int rr = r + 1; rr < RANK_NB; ++rr) {
            white_ahead |= rank_bb(static_cast<Rank>(rr));
        }
        Bitboard black_ahead = BB_EMPTY;
        for (int rr = 0; rr < r; ++rr) {
            black_ahead |= rank_bb(static_cast<Rank>(rr));
        }

        m.forward_file[0][static_cast<std::size_t>(sq)] =
            file_bb(static_cast<File>(f)) & white_ahead;
        m.forward_file[1][static_cast<std::size_t>(sq)] =
            file_bb(static_cast<File>(f)) & black_ahead;

        m.passed_pawn[0][static_cast<std::size_t>(sq)] = span_files & white_ahead;
        m.passed_pawn[1][static_cast<std::size_t>(sq)] = span_files & black_ahead;

        // 3x3 ring around the king plus one rank ahead toward the enemy.
        Bitboard ring = square_bb(s);
        ring |= shift<Direction::North>(ring) | shift<Direction::South>(ring);
        ring |= shift<Direction::East>(ring) | shift<Direction::West>(ring);

        m.king_zone[0][static_cast<std::size_t>(sq)] = ring | shift<Direction::North>(ring);
        m.king_zone[1][static_cast<std::size_t>(sq)] = ring | shift<Direction::South>(ring);
    }

    return m;
}

inline constexpr EvalMasks EVAL_MASKS = make_eval_masks();

// ---------------------------------------------------------------------------
// Piece-square tables: [piece type][row][file], row 0 == rank 8, file 0 == a
// ---------------------------------------------------------------------------

constexpr int PST_MG[PIECE_TYPE_NB][8][8] = {
    {},  // None
    {
        // Pawn
        {0, 0, 0, 0, 0, 0, 0, 0},
        {50, 50, 50, 50, 50, 50, 50, 50},
        {10, 10, 20, 30, 30, 20, 10, 10},
        {5, 5, 10, 25, 25, 10, 5, 5},
        {0, 0, 0, 20, 20, 0, 0, 0},
        {5, -5, -10, 0, 0, -10, -5, 5},
        {5, 10, 10, -20, -20, 10, 10, 5},
        {0, 0, 0, 0, 0, 0, 0, 0},
    },
    {
        // Knight
        {-50, -40, -30, -30, -30, -30, -40, -50},
        {-40, -20, 0, 0, 0, 0, -20, -40},
        {-30, 0, 10, 15, 15, 10, 0, -30},
        {-30, 5, 15, 20, 20, 15, 5, -30},
        {-30, 0, 15, 20, 20, 15, 0, -30},
        {-30, 5, 10, 15, 15, 10, 5, -30},
        {-40, -20, 0, 5, 5, 0, -20, -40},
        {-50, -40, -30, -30, -30, -30, -40, -50},
    },
    {
        // Bishop
        {-20, -10, -10, -10, -10, -10, -10, -20},
        {-10, 0, 0, 0, 0, 0, 0, -10},
        {-10, 0, 5, 10, 10, 5, 0, -10},
        {-10, 5, 5, 10, 10, 5, 5, -10},
        {-10, 0, 10, 10, 10, 10, 0, -10},
        {-10, 10, 10, 10, 10, 10, 10, -10},
        {-10, 5, 0, 0, 0, 0, 5, -10},
        {-20, -10, -10, -10, -10, -10, -10, -20},
    },
    {
        // Rook
        {0, 0, 0, 0, 0, 0, 0, 0},
        {5, 10, 10, 10, 10, 10, 10, 5},
        {-5, 0, 0, 0, 0, 0, 0, -5},
        {-5, 0, 0, 0, 0, 0, 0, -5},
        {-5, 0, 0, 0, 0, 0, 0, -5},
        {-5, 0, 0, 0, 0, 0, 0, -5},
        {-5, 0, 0, 0, 0, 0, 0, -5},
        {0, 0, 0, 5, 5, 0, 0, 0},
    },
    {
        // Queen
        {-20, -10, -10, -5, -5, -10, -10, -20},
        {-10, 0, 0, 0, 0, 0, 0, -10},
        {-10, 0, 5, 5, 5, 5, 0, -10},
        {-5, 0, 5, 5, 5, 5, 0, -5},
        {0, 0, 5, 5, 5, 5, 0, -5},
        {-10, 5, 5, 5, 5, 5, 0, -10},
        {-10, 0, 5, 0, 0, 0, 0, -10},
        {-20, -10, -10, -5, -5, -10, -10, -20},
    },
    {
        // King
        {-30, -40, -40, -50, -50, -40, -40, -30},
        {-30, -40, -40, -50, -50, -40, -40, -30},
        {-30, -40, -40, -50, -50, -40, -40, -30},
        {-30, -40, -40, -50, -50, -40, -40, -30},
        {-20, -30, -30, -40, -40, -30, -30, -20},
        {-10, -20, -20, -20, -20, -20, -20, -10},
        {20, 20, 0, 0, 0, 0, 20, 20},
        {20, 30, 10, 0, 0, 10, 30, 20},
    },
};

constexpr int PST_EG[PIECE_TYPE_NB][8][8] = {
    {},  // None
    {
        // Pawn: the further it has marched, the better
        {0, 0, 0, 0, 0, 0, 0, 0},
        {100, 100, 100, 100, 100, 100, 100, 100},
        {55, 55, 55, 55, 55, 55, 55, 55},
        {30, 30, 30, 30, 30, 30, 30, 30},
        {15, 15, 15, 15, 15, 15, 15, 15},
        {8, 8, 8, 8, 8, 8, 8, 8},
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0, 0, 0, 0, 0, 0, 0, 0},
    },
    {
        // Knight
        {-40, -20, -10, -10, -10, -10, -20, -40},
        {-20, -5, 5, 10, 10, 5, -5, -20},
        {-10, 5, 15, 20, 20, 15, 5, -10},
        {-10, 10, 20, 25, 25, 20, 10, -10},
        {-10, 10, 20, 25, 25, 20, 10, -10},
        {-10, 5, 15, 20, 20, 15, 5, -10},
        {-20, -5, 5, 10, 10, 5, -5, -20},
        {-40, -20, -10, -10, -10, -10, -20, -40},
    },
    {
        // Bishop
        {-15, -5, -5, -5, -5, -5, -5, -15},
        {-5, 5, 5, 5, 5, 5, 5, -5},
        {-5, 5, 10, 10, 10, 10, 5, -5},
        {-5, 5, 10, 15, 15, 10, 5, -5},
        {-5, 5, 10, 15, 15, 10, 5, -5},
        {-5, 5, 10, 10, 10, 10, 5, -5},
        {-5, 5, 5, 5, 5, 5, 5, -5},
        {-15, -5, -5, -5, -5, -5, -5, -15},
    },
    {
        // Rook
        {-5, -5, -5, -5, -5, -5, -5, -5},
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0, 0, 0, 0, 0, 0, 0, 0},
    },
    {
        // Queen
        {-10, -5, -5, -5, -5, -5, -5, -10},
        {-5, 0, 0, 0, 0, 0, 0, -5},
        {-5, 0, 5, 5, 5, 5, 0, -5},
        {-5, 0, 5, 10, 10, 5, 0, -5},
        {-5, 0, 5, 10, 10, 5, 0, -5},
        {-5, 0, 5, 5, 5, 5, 0, -5},
        {-5, 0, 0, 0, 0, 0, 0, -5},
        {-10, -5, -5, -5, -5, -5, -5, -10},
    },
    {
        // King: centralise
        {-50, -40, -30, -20, -20, -30, -40, -50},
        {-30, -20, -10, 0, 0, -10, -20, -30},
        {-30, -10, 20, 30, 30, 20, -10, -30},
        {-30, -10, 30, 40, 40, 30, -10, -30},
        {-30, -10, 30, 40, 40, 30, -10, -30},
        {-30, -10, 20, 30, 30, 20, -10, -30},
        {-30, -30, 0, 0, 0, 0, -30, -30},
        {-50, -30, -30, -30, -30, -30, -30, -50},
    },
};

/// Row in the tables for square `s` as seen by `c`: White reads the tables
/// bottom-up (rank 1 is row 7), Black reads them mirrored.
constexpr int table_row(Color c, Square s) noexcept {
    const int rank = static_cast<int>(rank_of(s));
    return c == Color::White ? 7 - rank : rank;
}

constexpr int table_file(Square s) noexcept { return static_cast<int>(file_of(s)); }

int apply_nnue_endgame_terms(const Board& board, int stm_eval) noexcept {
    int phase = 0;
    for (int type = static_cast<int>(PieceType::Knight);
         type <= static_cast<int>(PieceType::Queen); ++type) {
        phase += PHASE_WEIGHT[static_cast<std::size_t>(type)] *
                 popcount(board.pieces(static_cast<PieceType>(type)));
    }
    phase = std::min(phase, PHASE_MAX);

    if (phase > 6) return stm_eval;

    if (std::abs(stm_eval) >= 250 && phase <= 4) {
        const Color us = board.side_to_move();
        const Color winner = stm_eval > 0 ? us : ~us;
        const Color loser = ~winner;

        const Square loser_king = board.king_square(loser);
        const int loser_file = static_cast<int>(file_of(loser_king));
        const int loser_rank = static_cast<int>(rank_of(loser_king));
        const int loser_king_center_dist =
            std::max(3 - loser_file, loser_file - 4) +
            std::max(3 - loser_rank, loser_rank - 4);

        const Square winner_king = board.king_square(winner);
        const int winner_file = static_cast<int>(file_of(winner_king));
        const int winner_rank = static_cast<int>(rank_of(winner_king));
        const int king_dist =
            std::abs(winner_file - loser_file) + std::abs(winner_rank - loser_rank);

        const int mop_up =
            (loser_king_center_dist * 12 + (14 - king_dist) * 5) * (5 - phase);
        stm_eval += winner == us ? mop_up : -mop_up;
    }

    if (phase == 2 &&
        popcount(board.pieces(Color::White, PieceType::Bishop)) == 1 &&
        popcount(board.pieces(Color::Black, PieceType::Bishop)) == 1 &&
        board.pieces(PieceType::Knight) == 0 &&
        board.pieces(PieceType::Rook) == 0 &&
        board.pieces(PieceType::Queen) == 0) {
        const Square wb = lsb(board.pieces(Color::White, PieceType::Bishop));
        const Square bb = lsb(board.pieces(Color::Black, PieceType::Bishop));
        const bool opposite_colored =
            ((static_cast<int>(file_of(wb)) + static_cast<int>(rank_of(wb))) & 1) !=
            ((static_cast<int>(file_of(bb)) + static_cast<int>(rank_of(bb))) & 1);
        if (opposite_colored) stm_eval = (stm_eval * 65) / 100;
    }

    if ((board.pieces(Color::White, PieceType::Pawn) |
         board.pieces(Color::Black, PieceType::Pawn)) == 0 &&
        phase <= 2 && std::abs(stm_eval) < 400) {
        stm_eval = (stm_eval * 25) / 100;
    }

    return stm_eval;
}

}  // namespace

int evaluate(const Board& board) noexcept {
    if (nnue::is_loaded() && nnue::is_enabled()) {
        const int nnue_score =
            nnue::evaluate_nnue(board.current_accumulator(), board.side_to_move());
        const int adjusted = apply_nnue_endgame_terms(board, nnue_score);
        return std::clamp(adjusted, -28000, 28000);
    }

    int mg = 0;
    int eg = 0;
    int phase = 0;
    std::array<Bitboard, COLOR_NB> passed_pawns{};

    const Bitboard occ = board.occupancy();
    const std::array<Bitboard, COLOR_NB> pawns = {
        board.pieces(Color::White, PieceType::Pawn),
        board.pieces(Color::Black, PieceType::Pawn),
    };
    const std::array<Bitboard, COLOR_NB> mobility_area = {
        ~(pawns[0] | board.pieces(Color::White, PieceType::King) |
          pawn_attacks(Color::Black, pawns[1])),
        ~(pawns[1] | board.pieces(Color::Black, PieceType::King) |
          pawn_attacks(Color::White, pawns[0])),
    };
    const std::array<Bitboard, COLOR_NB> enemy_king_zone = {
        EVAL_MASKS.king_zone[1][static_cast<std::size_t>(board.king_square(Color::Black))],
        EVAL_MASKS.king_zone[0][static_cast<std::size_t>(board.king_square(Color::White))],
    };

    // Indexed by the defending king's color.
    std::array<int, COLOR_NB> king_attackers{};
    std::array<int, COLOR_NB> king_attack_units{};

    for (int color = 0; color < COLOR_NB; ++color) {
        const Color c = static_cast<Color>(color);
        const Color them = ~c;
        const int sign = c == Color::White ? 1 : -1;
        const Bitboard our_pawns = pawns[static_cast<std::size_t>(color)];
        const Bitboard their_pawns = pawns[static_cast<std::size_t>(them)];
        const Bitboard mob_mask = mobility_area[static_cast<std::size_t>(color)];
        const Bitboard target_kz = enemy_king_zone[static_cast<std::size_t>(color)];

        for (int type = 1; type < PIECE_TYPE_NB; ++type) {
            const PieceType pt = static_cast<PieceType>(type);
            Bitboard bb = board.pieces(c, pt);
            const int count = popcount(bb);
            if (count == 0) continue;

            phase += PHASE_WEIGHT[static_cast<std::size_t>(type)] * count;
            mg += sign * MATERIAL_MG[static_cast<std::size_t>(type)] * count;
            eg += sign * MATERIAL_EG[static_cast<std::size_t>(type)] * count;

            while (bb) {
                const Square s = pop_lsb(bb);
                const std::size_t sq_idx = static_cast<std::size_t>(s);
                const int row = table_row(c, s);
                const int file = table_file(s);
                mg += sign * PST_MG[type][row][file];
                eg += sign * PST_EG[type][row][file];

                if (pt == PieceType::Pawn) {
                    // Passed pawn
                    if ((EVAL_MASKS.passed_pawn[static_cast<std::size_t>(color)][sq_idx] &
                         their_pawns) == 0) {
                        passed_pawns[static_cast<std::size_t>(color)] |= square_bb(s);
                        const int rel_r = static_cast<int>(relative_rank(c, rank_of(s)));
                        mg += sign * PASSED_BONUS_MG[static_cast<std::size_t>(rel_r)];
                        eg += sign * PASSED_BONUS_EG[static_cast<std::size_t>(rel_r)];

                        if ((pawn_attacks(c, our_pawns) & square_bb(s)) != 0) {
                            eg += sign * PASSED_SUPPORTED_EG;
                        }
                    }
                    // Isolated pawn
                    if ((EVAL_MASKS.adjacent_files[static_cast<std::size_t>(file)] & our_pawns) ==
                        0) {
                        mg += sign * ISOLATED_PAWN_MG;
                        eg += sign * ISOLATED_PAWN_EG;
                    }
                    // Doubled pawn (another friendly pawn ahead on the same file)
                    if ((EVAL_MASKS.forward_file[static_cast<std::size_t>(color)][sq_idx] &
                         our_pawns) != 0) {
                        mg += sign * DOUBLED_PAWN_MG;
                        eg += sign * DOUBLED_PAWN_EG;
                    }
                } else if (pt != PieceType::King) {
                    // Rooks on open / semi-open files and 7th rank
                    if (pt == PieceType::Rook) {
                        const Bitboard fbb = file_bb(file_of(s));
                        if ((fbb & our_pawns) == 0) {
                            if ((fbb & their_pawns) == 0) {
                                mg += sign * ROOK_OPEN_MG;
                                eg += sign * ROOK_OPEN_EG;
                            } else {
                                mg += sign * ROOK_SEMIOPEN_MG;
                                eg += sign * ROOK_SEMIOPEN_EG;
                            }
                        }

                        if (relative_rank(c, rank_of(s)) == Rank::R7) {
                            const Square their_ksq = board.king_square(them);
                            if (relative_rank(c, rank_of(their_ksq)) == Rank::R8 ||
                                (their_pawns & rank_bb(s)) != 0) {
                                mg += sign * ROOK_SEVENTH_MG;
                                eg += sign * ROOK_SEVENTH_EG;
                            }
                        }
                    }

                    // Mobility & king-zone pressure
                    Bitboard attacks = BB_EMPTY;
                    switch (pt) {
                        case PieceType::Knight: attacks = knight_attacks(s); break;
                        case PieceType::Bishop: attacks = bishop_attacks(s, occ); break;
                        case PieceType::Rook:   attacks = rook_attacks(s, occ); break;
                        case PieceType::Queen:  attacks = queen_attacks(s, occ); break;
                        default: break;
                    }

                    const int mob = popcount(attacks & mob_mask) -
                                    MOBILITY_CENTER[static_cast<std::size_t>(type)];
                    mg += sign * mob * MOBILITY_BONUS_MG[static_cast<std::size_t>(type)];
                    eg += sign * mob * MOBILITY_BONUS_EG[static_cast<std::size_t>(type)];

                    const Bitboard kz_hits = attacks & target_kz;
                    if (kz_hits != 0) {
                        const std::size_t def_idx = static_cast<std::size_t>(them);
                        ++king_attackers[def_idx];
                        king_attack_units[def_idx] +=
                            KING_ATTACK_WEIGHT[static_cast<std::size_t>(type)] +
                            (popcount(kz_hits) - 1);
                    }
                }
            }

            if (pt == PieceType::Bishop && count >= 2) {
                mg += sign * BISHOP_PAIR_MG;
                eg += sign * BISHOP_PAIR_EG;
            }
        }
    }

    // King safety (middlegame): pawn shield, open files around king, and
    // non-linear attacker penalty.
    for (int color = 0; color < COLOR_NB; ++color) {
        const Color c = static_cast<Color>(color);
        const Color them = ~c;
        const int sign = c == Color::White ? 1 : -1;
        const Bitboard our_pawns = pawns[static_cast<std::size_t>(color)];
        const Bitboard their_pawns = pawns[static_cast<std::size_t>(them)];

        const Square ksq = board.king_square(c);
        const int kf = static_cast<int>(file_of(ksq));
        const int rel_kr = static_cast<int>(relative_rank(c, rank_of(ksq)));

        int safety_mg = 0;
        const int f_min = std::max(0, kf - 1);
        const int f_max = std::min(FILE_NB - 1, kf + 1);

        for (int f = f_min; f <= f_max; ++f) {
            const Bitboard fbb = file_bb(static_cast<File>(f));
            const Bitboard our_file_pawns = our_pawns & fbb;

            if (rel_kr <= 1) {
                const Rank close_rank = relative_rank(c, static_cast<Rank>(rel_kr + 1));
                const Rank far_rank = relative_rank(c, static_cast<Rank>(rel_kr + 2));

                if ((our_file_pawns & rank_bb(close_rank)) != 0) {
                    safety_mg += SHIELD_CLOSE_BONUS;
                } else if ((our_file_pawns & rank_bb(far_rank)) != 0) {
                    safety_mg += SHIELD_FAR_BONUS;
                } else {
                    safety_mg += SHIELD_MISSING_PENALTY;
                }
            }

            if (our_file_pawns == 0) {
                safety_mg += (their_pawns & fbb) == 0 ? KING_OPEN_FILE_PENALTY
                                                      : KING_SEMIOPEN_FILE_PENALTY;
            }
        }

        const int attackers = king_attackers[static_cast<std::size_t>(color)];
        int units = king_attack_units[static_cast<std::size_t>(color)];
        if (board.pieces(them, PieceType::Queen) == 0) units /= 2;

        int attack_penalty = 0;
        if (attackers >= 2) {
            attack_penalty = std::min(500, units * units * 2);
        } else if (attackers == 1) {
            attack_penalty = units * 5;
        }

        int attacker_material = 0;
        int defender_material = 0;
        for (int type = 1; type < PIECE_TYPE_NB - 1; ++type) {
            attacker_material += MATERIAL_MG[static_cast<std::size_t>(type)] *
                                 popcount(board.pieces(them, static_cast<PieceType>(type)));
            defender_material += MATERIAL_MG[static_cast<std::size_t>(type)] *
                                 popcount(board.pieces(c, static_cast<PieceType>(type)));
        }
        if (attacker_material + 300 <= defender_material) {
            attack_penalty = attack_penalty * 50 / 100;
        }
        safety_mg -= attack_penalty;

        mg += sign * safety_mg;

        // Middlegame space: safe central squares behind our pawns.
        const Bitboard behind =
            c == Color::White ? ((our_pawns >> 8) | (our_pawns >> 16) | (our_pawns >> 24))
                              : ((our_pawns << 8) | (our_pawns << 16) | (our_pawns << 24));
        const Bitboard safe_space =
            SPACE_ZONE[static_cast<std::size_t>(color)] & ~our_pawns &
            ~pawn_attacks(them, their_pawns) & behind;
        mg += sign * popcount(safe_space) * SPACE_BONUS_MG;
    }

    // Advanced endgame pawn and rook terms.  These are deliberately EG terms
    // and are tapered away when the phase is still full.
    if (phase <= 8) {
        for (int color = 0; color < COLOR_NB; ++color) {
            const Color c = static_cast<Color>(color);
            const Color them = ~c;
            const int sign = c == Color::White ? 1 : -1;
            const Bitboard own_passed = passed_pawns[static_cast<std::size_t>(color)];
            const Bitboard enemy_passed = passed_pawns[static_cast<std::size_t>(them)];
            const Square ksq = board.king_square(c);
            const Square enemy_ksq = board.king_square(them);

            Bitboard own_passed_scan = own_passed;
            while (own_passed_scan) {
                const Square ps = pop_lsb(own_passed_scan);
                const int pf = static_cast<int>(file_of(ps));
                const int pr = static_cast<int>(relative_rank(c, rank_of(ps)));
                const int king_distance =
                    std::max(std::abs(static_cast<int>(file_of(ksq)) - pf),
                             std::abs(static_cast<int>(relative_rank(c, rank_of(ksq))) - pr));

                if (king_distance <= 3) {
                    const int scale = 4 - king_distance;
                    mg += sign * scale * KING_NEAR_PASSED_MG;
                    eg += sign * scale * KING_NEAR_PASSED_EG;
                }

                // Adjacent passed pawns on the same or neighbouring relative
                // rank form a connected chain.
                if (pf > 0 &&
                    ((own_passed & square_bb(make_square(static_cast<File>(pf - 1),
                                                          rank_of(ps)))) != 0 ||
                     (pf < FILE_NB - 1 &&
                      (own_passed & square_bb(make_square(static_cast<File>(pf + 1),
                                                           rank_of(ps)))) != 0))) {
                    eg += sign * CONNECTED_PASSED_EG[static_cast<std::size_t>(pr)];
                }
            }

            Bitboard enemy_pawns = enemy_passed;
            while (enemy_pawns) {
                const Square ps = pop_lsb(enemy_pawns);
                const int pf = static_cast<int>(file_of(ps));
                const int pr = static_cast<int>(relative_rank(c, rank_of(ps)));
                const int own_enemy_distance =
                    std::max(std::abs(static_cast<int>(file_of(ksq)) - pf),
                             std::abs(static_cast<int>(relative_rank(c, rank_of(ksq))) - pr));
                const int enemy_king_distance =
                    std::max(std::abs(static_cast<int>(file_of(enemy_ksq)) - pf),
                             std::abs(static_cast<int>(relative_rank(them, rank_of(enemy_ksq))) -
                                      pr));
                if (own_enemy_distance >= 4) {
                    mg -= sign * KING_FAR_FROM_ENEMY_PASSED_MG;
                    eg -= sign * KING_FAR_FROM_ENEMY_PASSED_EG;
                }
                (void)enemy_king_distance;
            }

            // Tarrasch: a rook is behind a passed pawn, whether it belongs to
            // the pawn owner or to the opposing side.
            Bitboard rooks = board.pieces(c, PieceType::Rook);
            while (rooks) {
                const Square rs = pop_lsb(rooks);
                const int rf = static_cast<int>(file_of(rs));
                const int rr = static_cast<int>(rank_of(rs));
                Bitboard all_passed = passed_pawns[0] | passed_pawns[1];
                Bitboard column = all_passed & file_bb(static_cast<File>(rf));
                while (column) {
                    const Square ps = pop_lsb(column);
                    const Color pawn_owner = (passed_pawns[0] & square_bb(ps)) != 0
                                                 ? Color::White
                                                 : Color::Black;
                    const bool behind =
                        pawn_owner == Color::White ? rr < static_cast<int>(rank_of(ps))
                                                   : rr > static_cast<int>(rank_of(ps));
                    if (behind) eg += sign * TARRASCH_ROOK_EG;
                }
            }
        }
    }

    phase = std::min(phase, PHASE_MAX);

    // Tapered score, still from White's point of view.
    const int score = (mg * phase + eg * (PHASE_MAX - phase)) / PHASE_MAX;

    return (board.side_to_move() == Color::White ? score : -score) + TEMPO_BONUS;
}

}  // namespace uc
