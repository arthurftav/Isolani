#include "book.hpp"
#include "uci.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace uc;

namespace {

int checks = 0;
int failures = 0;

void check(bool condition, const std::string& what) {
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

void write_be16(std::ofstream& out, std::uint16_t value) {
    const unsigned char bytes[2] = {
        static_cast<unsigned char>((value >> 8) & 0xff),
        static_cast<unsigned char>(value & 0xff),
    };
    out.write(reinterpret_cast<const char*>(bytes), 2);
}

void write_be32(std::ofstream& out, std::uint32_t value) {
    const unsigned char bytes[4] = {
        static_cast<unsigned char>((value >> 24) & 0xff),
        static_cast<unsigned char>((value >> 16) & 0xff),
        static_cast<unsigned char>((value >> 8) & 0xff),
        static_cast<unsigned char>(value & 0xff),
    };
    out.write(reinterpret_cast<const char*>(bytes), 4);
}

void write_be64(std::ofstream& out, std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        const unsigned char byte =
            static_cast<unsigned char>((value >> shift) & 0xff);
        out.write(reinterpret_cast<const char*>(&byte), 1);
    }
}

std::uint16_t raw_move(Square from, Square to, PieceType promotion = PieceType::None) {
    std::uint16_t raw = static_cast<std::uint16_t>(to) |
                        (static_cast<std::uint16_t>(from) << 6);
    if (promotion != PieceType::None) {
        raw |= static_cast<std::uint16_t>(static_cast<int>(promotion) - 1) << 12;
    }
    return raw;
}

}  // namespace

int main() {
    Board start;
    check(start.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"),
          "book: parse start position");

    const std::uint64_t start_key = polyglot_key(start);
    check(start_key == 0x463B96181691FC9CULL,
          "book: standard Polyglot start-position hash");

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ultrachess_polyglot_test.bin";
    {
        std::ofstream out(path, std::ios::binary);
        write_be64(out, start_key);
        write_be16(out, raw_move(Square::E2, Square::E4));
        write_be16(out, 100);
        write_be32(out, 1234);

        write_be64(out, start_key);
        write_be16(out, raw_move(Square::D2, Square::D4));
        write_be16(out, 1);
        write_be32(out, 5678);
    }

    OpeningBook book;
    check(book.load(path.string()), "book: mini Polyglot file loads");
    const std::vector<PolyglotEntry> entries = book.find(start);
    check(entries.size() == 2, "book: both entries found for start position");
    if (entries.size() == 2) {
        check(entries[0].weight == 100 && entries[1].weight == 1,
              "book: entry weights and sorting preserved");
        check(entries[0].move == Move(Square::E2, Square::E4),
              "book: raw move E2E4 decoded");
        check(entries[1].move == Move(Square::D2, Square::D4),
              "book: raw move D2D4 decoded");
    }

    const Move choice = book.weighted_choice(start);
    check(choice == Move(Square::E2, Square::E4),
          "book: weighted choice favors the 100-weight move");

    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);
        uci.execute_line("setoption name BookFile value " + path.string());
        uci.execute_line("position startpos");
        uci.execute_line("go depth 20");
        uci.wait();

        check(out.str().find("bestmove e2e4") != std::string::npos,
              "book: UCI returns the opening-book move without searching");
    }

    std::error_code ignored;
    std::filesystem::remove(path, ignored);

    if (failures == 0) {
        std::printf("ALL %d BOOK CHECKS PASSED\n", checks);
        return 0;
    }
    std::printf("%d / %d BOOK CHECKS FAILED\n", failures, checks);
    return 1;
}
