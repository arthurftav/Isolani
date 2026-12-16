#pragma once

#include "types.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace uc {

class Board;

namespace nnue {

inline constexpr int INPUT_SIZE = 768;
inline constexpr int HIDDEN_SIZE = 256;
inline constexpr int QA = 255;
inline constexpr int QB = 64;
inline constexpr int SCALE = 400;

struct alignas(64) Network {
    std::int16_t feature_weights[INPUT_SIZE][HIDDEN_SIZE]{};
    std::int16_t feature_biases[HIDDEN_SIZE]{};
    std::int16_t output_weights[2][HIDDEN_SIZE]{};
    std::int32_t output_bias = 0;
};

struct alignas(64) Accumulator {
    std::int16_t values[COLOR_NB][HIDDEN_SIZE]{};

    constexpr bool operator==(const Accumulator&) const noexcept = default;
};

bool load_network(const std::string& path);
void clear_network() noexcept;
bool is_loaded() noexcept;
void set_enabled(bool enabled) noexcept;
bool is_enabled() noexcept;
std::uint64_t network_generation() noexcept;

void init_default_weights() noexcept;

void refresh_accumulator(const Board& board, Accumulator& accumulator) noexcept;
void update_feature_add(Accumulator& accumulator, Color piece_color, PieceType piece_type,
                       Square square) noexcept;
void update_feature_sub(Accumulator& accumulator, Color piece_color, PieceType piece_type,
                       Square square) noexcept;

int evaluate_nnue(const Accumulator& accumulator, Color side_to_move) noexcept;

}  // namespace nnue
}  // namespace uc
