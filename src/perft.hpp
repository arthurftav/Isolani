#pragma once

// ---------------------------------------------------------------------------
// Ultrachess - perft.
//
// perft(depth) counts the leaf nodes of the legal move tree, which is the
// standard way to validate move generation against published node counts.
// ---------------------------------------------------------------------------

#include "board.hpp"

#include <cstdint>
#include <iosfwd>

namespace uc {

/// Node count plus the time spent producing it.
struct PerftStats {
    std::uint64_t nodes = 0;
    double seconds = 0.0;

    double nps() const noexcept {
        return seconds > 0.0 ? static_cast<double>(nodes) / seconds : 0.0;
    }
};

/// Number of leaf nodes at `depth`.  depth 0 counts the position itself as one
/// node.  `board` is left exactly as it was.
std::uint64_t perft(Board& board, int depth);

/// perft() with wall-clock timing.
PerftStats perft_timed(Board& board, int depth);

/// One level of the tree: writes "<uci move> <nodes>" per root move, then a
/// "total", "time" and "nps" line.  Timing covers the search only, not the
/// formatting, so NPS stays honest on deep runs.  The board is restored.
PerftStats perft_divide(Board& board, int depth, std::ostream& out);

}  // namespace uc
