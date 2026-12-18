#include "board.hpp"
#include "datagen.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>

using namespace uc;

namespace {

int checks = 0;
int failures = 0;

void check(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}

bool pieces_equal(const BulletEntry& entry,
                  const std::array<std::uint8_t, 16>& expected) {
    return std::equal(std::begin(entry.pcs), std::end(entry.pcs), expected.begin());
}

}  // namespace

int main() {
    static_assert(sizeof(BulletEntry) == 32);

    constexpr const char* WHITE_FEN =
        "3qk2r/8/8/3p4/4P3/2n1B3/8/RQ2K3 w - - 0 1";
    constexpr const char* BLACK_FEN =
        "3qk2r/8/8/3p4/4P3/2n1B3/8/RQ2K3 b - - 0 1";

    Board white;
    check(white.set_fen(WHITE_FEN), "parse white-to-move encoding position");
    const BulletEntry white_entry = encode_bullet_entry(white, 1234, 2);
    constexpr std::array<std::uint8_t, 16> WHITE_PIECES{
        0x43, 0x95, 0x02, 0xC8, 0xBD, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    check(white_entry.occ == UINT64_C(0x9800000810140013),
          "white-to-move occupancy has expected squares");
    check(pieces_equal(white_entry, WHITE_PIECES),
          "white-to-move pieces use expected low-first nibbles");
    check(white_entry.ksq == 4 && white_entry.opp_ksq == 60,
          "white-to-move king squares are unmirrored");
    check(white_entry.score == 1234 && white_entry.result == 2,
          "white-to-move score and result are preserved");
    check(std::all_of(std::begin(white_entry.pad), std::end(white_entry.pad),
                      [](std::uint8_t byte) { return byte == 0; }),
          "white-to-move padding is zero");

    Board black;
    check(black.set_fen(BLACK_FEN), "parse black-to-move encoding position");
    const BulletEntry black_entry = encode_bullet_entry(black, -1234, 0);
    constexpr std::array<std::uint8_t, 16> BLACK_PIECES{
        0x54, 0x03, 0x18, 0xBA, 0xDC, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    check(black_entry.occ == UINT64_C(0x1300141008000098),
          "black-to-move occupancy is vertically mirrored");
    check(pieces_equal(black_entry, BLACK_PIECES),
          "black-to-move colors and piece nibbles use expected encoding");
    check(black_entry.ksq == 4 && black_entry.opp_ksq == 60,
          "black-to-move king squares are vertically mirrored");
    check(black_entry.score == -1234 && black_entry.result == 0,
          "black-to-move score and result are preserved");
    check(std::all_of(std::begin(black_entry.pad), std::end(black_entry.pad),
                      [](std::uint8_t byte) { return byte == 0; }),
          "black-to-move padding is zero");

    const auto unique_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path output =
        std::filesystem::temp_directory_path() /
        ("isolani_datagen_test_" + std::to_string(unique_id) + ".data");
    const bool generated = run_datagen(2, 500, output.string(), 2);
    check(generated, "tiny self-play datagen run succeeds");

    std::error_code file_error;
    const std::uintmax_t file_size = std::filesystem::file_size(output, file_error);
    check(!file_error && file_size > 0 && file_size % sizeof(BulletEntry) == 0,
          "datagen output is non-empty and contains whole 32-byte records");

    std::error_code remove_error;
    std::filesystem::remove(output, remove_error);

    std::printf("%d / %d datagen checks passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
