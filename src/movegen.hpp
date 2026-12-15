#pragma once

// ---------------------------------------------------------------------------
// Ultrachess - move generation.
//
// Two layers:
//
//   generate_pseudo_legal()  pieces, targets, promotions, en passant and
//                            castling; it does not care whether the king is
//                            left in check.
//
//   generate_legal()         runs the pseudo-legal list and keeps only moves
//                            that survive being played: make the move, ask the
//                            board whether the mover's king is attacked, undo.
//
// The second layer is deliberately the authority on legality.  It is a couple
// of board operations per move, but it cannot get pin detection, double check
// or - the classic trap - the horizontal en passant discovered check wrong,
// because it never reasons about those cases in the first place.  A pin-aware
// fast path can be layered on top later without changing this contract.
// ---------------------------------------------------------------------------

#include "board.hpp"
#include "types.hpp"

#include <array>
#include <cassert>
#include <cstddef>

namespace uc {

/// Fixed-capacity move buffer: move generation never allocates.  The maximum
/// number of legal moves in a position is 218, so 256 leaves headroom for the
/// pseudo-legal list too.
class MoveList {
public:
    static constexpr std::size_t CAPACITY = MAX_MOVES;

    constexpr void push(Move m) noexcept {
        assert(size_ < CAPACITY);
        // Defensive in release builds: drop instead of corrupting memory.
        if (size_ < CAPACITY) moves_[size_++] = m;
    }

    constexpr std::size_t size() const noexcept { return size_; }
    constexpr bool empty() const noexcept { return size_ == 0; }

    constexpr Move operator[](std::size_t index) const noexcept { return moves_[index]; }

    constexpr const Move* begin() const noexcept { return moves_.data(); }
    constexpr const Move* end() const noexcept { return moves_.data() + size_; }

    constexpr void clear() noexcept { size_ = 0; }

private:
    std::array<Move, CAPACITY> moves_{};
    std::size_t size_ = 0;
};

/// Appends every legal move for the side to move.  The board is restored to the
/// exact position it had on entry.
void generate_legal(Board& board, MoveList& out);

/// Appends pseudo-legal moves: correct origins, targets, promotions and special
/// flags, but the king may be left in check.  Castling is still rejected when
/// the king is in check or crosses an attacked square, since that is part of
/// what the move *is* rather than a king-safety detail.
void generate_pseudo_legal(const Board& board, MoveList& out);

}  // namespace uc
