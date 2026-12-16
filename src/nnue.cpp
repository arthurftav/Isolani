#include "nnue.hpp"

#include "bitboard.hpp"
#include "board.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <ios>
#include <memory>
#include <new>

#ifdef __AVX2__
#include <immintrin.h>
#endif

namespace uc::nnue {
namespace {

constexpr char NETWORK_MAGIC[] = "ISOLANI_NNUE_V1";
constexpr std::size_t NETWORK_MAGIC_SIZE = sizeof(NETWORK_MAGIC) - 1;
constexpr std::int64_t MAX_EVAL_SCORE = 30'000;

Network network{};
std::atomic<bool> loaded{false};
std::atomic<bool> enabled{true};
std::atomic<std::uint64_t> generation{0};

constexpr int feature_index(Color perspective, Color piece_color, PieceType piece_type,
                            Square square) noexcept {
    const int color_index = static_cast<int>(piece_color);
    const int type_index = static_cast<int>(piece_type) - 1;
    const int square_index =
        perspective == Color::White ? static_cast<int>(square)
                                    : static_cast<int>(square) ^ 56;
    const int feature_color = perspective == Color::White ? color_index : color_index ^ 1;
    return feature_color * 384 + type_index * 64 + square_index;
}

void apply_feature(Accumulator& accumulator, Color piece_color, PieceType piece_type,
                   Square square, int multiplier) noexcept {
    if (!is_ok(piece_color) || !is_ok(piece_type) || !is_ok(square)) return;

    for (int perspective = 0; perspective < COLOR_NB; ++perspective) {
        const int index = feature_index(static_cast<Color>(perspective), piece_color, piece_type,
                                        square);
        for (int neuron = 0; neuron < HIDDEN_SIZE; ++neuron) {
            const int value =
                static_cast<int>(accumulator.values[perspective][neuron]) +
                multiplier * static_cast<int>(
                                 network.feature_weights[index][neuron]);
            accumulator.values[perspective][neuron] =
                std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(value));
        }
    }
}

std::int64_t dot_screlu(const std::int16_t* values,
                        const std::int16_t* output_weights) noexcept {
    std::int64_t sum = 0;

#ifdef __AVX2__
    const __m256i zero = _mm256_setzero_si256();
    const __m256i upper = _mm256_set1_epi16(QA);
    alignas(32) std::int16_t clipped[16];
    alignas(32) std::int16_t weights[16];
    alignas(32) std::int32_t pair_squares[8];

    for (int i = 0; i < HIDDEN_SIZE; i += 16) {
        __m256i activation =
            _mm256_load_si256(reinterpret_cast<const __m256i*>(values + i));
        activation = _mm256_max_epi16(activation, zero);
        activation = _mm256_min_epi16(activation, upper);

        const __m256i weights_vector =
            _mm256_load_si256(reinterpret_cast<const __m256i*>(output_weights + i));
        const __m256i square_pairs = _mm256_madd_epi16(activation, activation);
        _mm256_store_si256(reinterpret_cast<__m256i*>(clipped), activation);
        _mm256_store_si256(reinterpret_cast<__m256i*>(weights), weights_vector);
        _mm256_store_si256(reinterpret_cast<__m256i*>(pair_squares), square_pairs);

        for (int pair = 0; pair < 8; ++pair) {
            const int first = pair * 2;
            const std::int64_t weight0 = weights[first];
            const std::int64_t weight_delta =
                static_cast<std::int64_t>(weights[first + 1]) - weight0;
            const std::int64_t second = clipped[first + 1];
            sum += static_cast<std::int64_t>(pair_squares[pair]) * weight0 +
                   weight_delta * second * second;
        }
    }
#else
    for (int i = 0; i < HIDDEN_SIZE; ++i) {
        const int activation = std::clamp(static_cast<int>(values[i]), 0, QA);
        sum += static_cast<std::int64_t>(activation) * activation * output_weights[i];
    }
#endif

    return sum;
}

}  // namespace

bool load_network(const std::string& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;

    const std::streamoff expected_size =
        static_cast<std::streamoff>(NETWORK_MAGIC_SIZE + sizeof(Network));
    if (input.tellg() != expected_size) return false;
    input.seekg(0, std::ios::beg);

    char magic[NETWORK_MAGIC_SIZE]{};
    input.read(magic, static_cast<std::streamsize>(NETWORK_MAGIC_SIZE));
    if (!input || std::memcmp(magic, NETWORK_MAGIC, NETWORK_MAGIC_SIZE) != 0) return false;

    std::unique_ptr<Network> candidate(new (std::nothrow) Network{});
    if (!candidate) return false;
    input.read(reinterpret_cast<char*>(candidate.get()),
               static_cast<std::streamsize>(sizeof(Network)));
    if (!input) return false;

    network = *candidate;
    generation.fetch_add(1, std::memory_order_acq_rel);
    loaded.store(true, std::memory_order_release);
    return true;
}

void clear_network() noexcept {
    loaded.store(false, std::memory_order_release);
    network = Network{};
    generation.fetch_add(1, std::memory_order_acq_rel);
}

bool is_loaded() noexcept { return loaded.load(std::memory_order_acquire); }

void set_enabled(bool value) noexcept { enabled.store(value, std::memory_order_release); }

bool is_enabled() noexcept { return enabled.load(std::memory_order_acquire); }

std::uint64_t network_generation() noexcept {
    return generation.load(std::memory_order_acquire);
}

void init_default_weights() noexcept {
    loaded.store(false, std::memory_order_release);
    for (int feature = 0; feature < INPUT_SIZE; ++feature) {
        for (int neuron = 0; neuron < HIDDEN_SIZE; ++neuron) {
            const int value = (feature * 13 + neuron * 17 + (feature / 64) * 3) % 7 - 3;
            network.feature_weights[feature][neuron] = static_cast<std::int16_t>(value);
        }
    }
    for (int neuron = 0; neuron < HIDDEN_SIZE; ++neuron) {
        network.feature_biases[neuron] = static_cast<std::int16_t>(neuron % 5 - 2);
        network.output_weights[0][neuron] =
            static_cast<std::int16_t>((neuron * 3) % 7 - 3);
        network.output_weights[1][neuron] =
            static_cast<std::int16_t>((neuron * 5 + 2) % 7 - 3);
    }

    network.output_bias = 0;
    generation.fetch_add(1, std::memory_order_acq_rel);
    loaded.store(true, std::memory_order_release);
}

void refresh_accumulator(const Board& board, Accumulator& accumulator) noexcept {
    for (int perspective = 0; perspective < COLOR_NB; ++perspective) {
        for (int neuron = 0; neuron < HIDDEN_SIZE; ++neuron) {
            accumulator.values[perspective][neuron] = network.feature_biases[neuron];
        }
    }

    for (int color = 0; color < COLOR_NB; ++color) {
        const Color piece_color = static_cast<Color>(color);
        for (int piece_type = static_cast<int>(PieceType::Pawn);
             piece_type <= static_cast<int>(PieceType::King); ++piece_type) {
            Bitboard pieces = board.pieces(piece_color, static_cast<PieceType>(piece_type));
            while (pieces != BB_EMPTY) {
                update_feature_add(accumulator, piece_color, static_cast<PieceType>(piece_type),
                                   pop_lsb(pieces));
            }
        }
    }
}

void update_feature_add(Accumulator& accumulator, Color piece_color, PieceType piece_type,
                        Square square) noexcept {
    apply_feature(accumulator, piece_color, piece_type, square, 1);
}

void update_feature_sub(Accumulator& accumulator, Color piece_color, PieceType piece_type,
                        Square square) noexcept {
    apply_feature(accumulator, piece_color, piece_type, square, -1);
}

int evaluate_nnue(const Accumulator& accumulator, Color side_to_move) noexcept {
    if (!is_ok(side_to_move)) return 0;

    const std::int64_t sum =
        dot_screlu(accumulator.values[static_cast<int>(side_to_move)], network.output_weights[0]) +
        dot_screlu(accumulator.values[static_cast<int>(~side_to_move)], network.output_weights[1]);
    const std::int64_t scaled =
        (sum / QA + network.output_bias) * SCALE / (QA * QB);
    return static_cast<int>(std::clamp(scaled, -MAX_EVAL_SCORE, MAX_EVAL_SCORE));
}

}  // namespace uc::nnue
