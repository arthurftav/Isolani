#pragma once

// ---------------------------------------------------------------------------
// Ultrachess - static evaluation.
//
// Tapered evaluation combining middlegame and endgame terms:
//   * material and piece-square tables, bishop pair
//   * pawn structure (passed, isolated, doubled pawns)
//   * piece mobility (safe squares) and rooks on open / semi-open files
//   * middlegame king safety (pawn shield, open files near king, and
//     non-linear king-zone attacker danger)
//   * endgame passed-pawn connectivity, king distance and Tarrasch rook
//
// Strictly antisymmetric: evaluate(pos) == -evaluate(mirror(pos)).
// ---------------------------------------------------------------------------

#include "board.hpp"

namespace uc {

/// Static evaluation in centipawns, from the point of view of the side to move.
/// Positive means the side to move is better.
int evaluate(const Board& board) noexcept;

}  // namespace uc
