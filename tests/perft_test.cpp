// ---------------------------------------------------------------------------
// Ultrachess - perft suite.
//
// Runs the six standard perft positions and compares the node counts with the
// published values.  This is the authoritative test of move generation: it
// covers castling (both sides, both colours), promotions, en passant, double
// check, pins, and the horizontal en passant discovered check.
//
//   perft_test          quick depths, suitable for ctest
//   perft_test --deep   the depths used for the full validation run
// ---------------------------------------------------------------------------

#include "board.hpp"
#include "movegen.hpp"
#include "perft.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>

using namespace uc;

namespace {

struct Case {
    const char* name;
    const char* fen;
    const std::uint64_t* counts;
    int quick_depth;
    int deep_depth;
};

constexpr std::uint64_t STARTPOS_COUNTS[] = {1ULL,      20ULL,     400ULL,      8902ULL,
                                             197281ULL, 4865609ULL, 119060324ULL};

constexpr std::uint64_t KIWIPETE_COUNTS[] = {1ULL,     48ULL,      2039ULL,      97862ULL,
                                             4085603ULL, 193690690ULL, 8031647685ULL};

constexpr std::uint64_t POSITION3_COUNTS[] = {1ULL,     14ULL,     191ULL,     2812ULL,
                                              43238ULL, 674624ULL, 11030083ULL, 178633661ULL};

constexpr std::uint64_t POSITION4_COUNTS[] = {1ULL,    6ULL,      264ULL,     9467ULL,
                                              422333ULL, 15833292ULL, 706045033ULL};

constexpr std::uint64_t POSITION5_COUNTS[] = {1ULL,     44ULL,     1486ULL,    62379ULL,
                                              2103487ULL, 89941194ULL};

constexpr std::uint64_t POSITION6_COUNTS[] = {1ULL,     46ULL,      2079ULL,      89890ULL,
                                              3894594ULL, 164075551ULL, 6923051137ULL};

constexpr Case CASES[] = {
    {"startpos", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", STARTPOS_COUNTS, 4,
     5},
    {"kiwipete", "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
     KIWIPETE_COUNTS, 3, 4},
    {"position3", "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", POSITION3_COUNTS, 5, 6},
    {"position4", "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
     POSITION4_COUNTS, 4, 5},
    {"position5", "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", POSITION5_COUNTS, 4,
     4},
    {"position6", "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
     POSITION6_COUNTS, 3, 4},
};

constexpr int CASE_COUNT = static_cast<int>(sizeof(CASES) / sizeof(CASES[0]));

int failures = 0;

void report(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

}  // namespace

int main(int argc, char** argv) {
    const bool deep = argc > 1 && std::strcmp(argv[1], "--deep") == 0;

    std::printf("perft suite (%s depths)\n", deep ? "deep" : "quick");
    std::printf("%-10s %3s %14s %14s  %-4s %9s %12s\n", "position", "d", "nodes", "expected", "ok",
                "time", "nps");
    std::printf("%s\n", std::string(80, '-').c_str());

    double total_seconds = 0.0;
    std::uint64_t total_nodes = 0;

    for (int i = 0; i < CASE_COUNT; ++i) {
        const Case& test = CASES[i];
        const int depth = deep ? test.deep_depth : test.quick_depth;

        Board board;
        if (!board.set_fen(test.fen)) {
            report(false, std::string("invalid FEN for ") + test.name);
            continue;
        }

        // depth 0 must always be the position itself.
        report(perft(board, 0) == 1, std::string(test.name) + ": perft(0) == 1");
        report(board.get_fen() == test.fen, std::string(test.name) + ": board unchanged by perft");

        const PerftStats stats = perft_timed(board, depth);
        total_seconds += stats.seconds;
        total_nodes += stats.nodes;

        const std::uint64_t expected = test.counts[depth];
        const bool ok = stats.nodes == expected;
        report(ok, std::string(test.name) + " depth " + std::to_string(depth));

        std::printf("%-10s %3d %14llu %14llu  %-4s %8.3fs %12llu\n", test.name, depth,
                    static_cast<unsigned long long>(stats.nodes),
                    static_cast<unsigned long long>(expected), ok ? "ok" : "FAIL",
                    stats.seconds, static_cast<unsigned long long>(stats.nps()));
    }

    // perft_divide must agree with perft, and must restore the board.
    {
        Board board;
        report(board.set_fen(CASES[1].fen), "kiwipete parse for divide");

        MoveList root_moves;
        generate_legal(board, root_moves);

        std::ostringstream sink;
        const PerftStats divide = perft_divide(board, 4, sink);

        std::uint64_t summed = 0;
        {
            std::istringstream lines(sink.str());
            std::string uci;
            std::uint64_t count = 0;
            while (lines >> uci) {
                if (uci == "total" || uci == "time" || uci == "nps") break;
                lines >> count;
                summed += count;
            }
        }

        report(divide.nodes == KIWIPETE_COUNTS[4], "divide total matches perft(4)");
        report(summed == divide.nodes, "divide per-move counts sum to the total");
        report(divide.nodes == perft(board, 4), "divide agrees with perft");
        report(board.get_fen() == CASES[1].fen, "divide restores the board");
        report(root_moves.size() == 48, "kiwipete has 48 root moves");
    }

    const double nps = total_seconds > 0.0 ? total_nodes / total_seconds : 0.0;
    std::printf("%s\n", std::string(80, '-').c_str());
    std::printf("%llu nodes in %.3f s (%.0f knps)\n",
                static_cast<unsigned long long>(total_nodes), total_seconds, nps / 1000.0);

    if (failures == 0) {
        std::printf("PERFT SUITE PASSED\n");
        return 0;
    }

    std::printf("%d FAILURES\n", failures);
    return 1;
}
