#pragma once

#include "board.hpp"
#include "types.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace uc {

struct PolyglotEntry {
    std::uint64_t key = 0;
    Move move = Move::none();
    std::uint16_t weight = 0;
    std::uint32_t learn = 0;
};

/// Standard Polyglot Zobrist key, including pieces, castling, legal en-passant
/// file and side to move.
std::uint64_t polyglot_key(const Board& board) noexcept;

class OpeningBook {
public:
    bool load(std::string_view path);
    void clear() noexcept;

    bool empty() const noexcept { return entries_.empty(); }
    std::vector<PolyglotEntry> find(std::uint64_t key) const;
    std::vector<PolyglotEntry> find(const Board& board) const;
    Move weighted_choice(const Board& board) const noexcept;

private:
    std::vector<PolyglotEntry> entries_;
};

}  // namespace uc
