#pragma once

#include "types.hpp"

#include <cstdint>
#include <string>

namespace uc {

class Board;

#pragma pack(push, 1)
struct BulletEntry {
    std::uint64_t occ = 0;
    std::uint8_t pcs[16]{};
    std::int16_t score = 0;
    std::uint8_t result = 0;
    std::uint8_t ksq = 0;
    std::uint8_t opp_ksq = 0;
    std::uint8_t pad[3]{};
};
#pragma pack(pop)

static_assert(sizeof(BulletEntry) == 32);

BulletEntry encode_bullet_entry(const Board& board, int score,
                                std::uint8_t result) noexcept;

bool run_datagen(std::uint64_t games, std::uint64_t nodes_per_move,
                 const std::string& output_file, unsigned threads);

}  // namespace uc
