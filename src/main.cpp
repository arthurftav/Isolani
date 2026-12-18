// ---------------------------------------------------------------------------
// Isolani - command line driver and UCI front end.
//
// Without arguments (or with `uci`) the engine speaks the UCI protocol on
// stdin/stdout, which is how a GUI launches it:
//
//   isolani                 UCI mode
//   isolani uci             UCI mode (explicit)
//
// The remaining commands are development tools and keep the previous behaviour:
//
//   isolani perft    <depth> [fen]
//   isolani divide   <depth> [fen]
//   isolani suite    [depth]
//   isolani bench    [depth]
//   isolani eval     [fen]
//   isolani search   <depth> [fen]
//   isolani movetime <ms>    [fen]
//
// The FEN may be passed as separate arguments (no quotes needed): everything
// after the numeric argument is joined back together.  Without a FEN the start
// position is used.
// ---------------------------------------------------------------------------

#include "board.hpp"
#include "datagen.hpp"
#include "eval.hpp"
#include "perft.hpp"
#include "search.hpp"
#include "tt.hpp"
#include "types.hpp"
#include "uci.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

using namespace uc;

namespace {

constexpr const char* STARTPOS_FEN =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

// Published perft counts, indexed by depth.  Sources: the Chess Programming
// Wiki perft page and the standard "perft suite" positions.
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

struct PerftCase {
    const char* name;
    const char* fen;
    const std::uint64_t* counts;
    int default_depth;
    int max_depth;
};

constexpr PerftCase SUITE[] = {
    {"startpos", STARTPOS_FEN, STARTPOS_COUNTS, 5, 6},
    {"kiwipete",
     "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", KIWIPETE_COUNTS, 4,
     6},
    {"position3", "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", POSITION3_COUNTS, 6, 7},
    {"position4",
     "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", POSITION4_COUNTS, 5, 6},
    {"position5", "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", POSITION5_COUNTS, 4,
     5},
    {"position6",
     "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10", POSITION6_COUNTS,
     4, 6},
};

constexpr int SUITE_SIZE = static_cast<int>(sizeof(SUITE) / sizeof(SUITE[0]));

void print_usage() {
    std::printf(
        "Isolani - UCI engine and perft/search tools\n"
        "\n"
        "Usage:\n"
        "  isolani                         UCI mode (what a GUI runs)\n"
        "  isolani uci                     UCI mode (explicit)\n"
        "  isolani perft    <depth> [fen]  timed perft, prints nodes/time/nps\n"
        "  isolani divide   <depth> [fen]  per-root-move breakdown\n"
        "  isolani suite    [depth]        six standard positions vs known counts\n"
        "  isolani bench    [depth]        NPS benchmark on four positions\n"
        "  isolani eval     [fen]          static evaluation of the position\n"
        "  isolani search   <depth> [fen]  fixed-depth iterative deepening\n"
        "  isolani movetime <ms>    [fen]  time-limited search\n"
        "  isolani datagen  <games> <nodes_per_move> <output_file> [threads]\n"
        "                                   self-play Bullet training data generator\n"
        "\n"
        "The FEN is everything after the numeric argument; without one the start\n"
        "position is used.  depth 0 counts the position itself (1 node).\n");
}

/// Everything from `first` onwards, joined by single spaces.
std::string join_arguments(int argc, char** argv, int first) {
    std::string joined;
    for (int i = first; i < argc; ++i) {
        if (!joined.empty()) joined += ' ';
        joined += argv[i];
    }
    return joined;
}

bool parse_int(const char* text, int& value) {
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);

    if (end == text || *end != '\0' || parsed < 0 || parsed > 32) return false;

    value = static_cast<int>(parsed);
    return true;
}

/// Non-negative integer with an explicit upper bound (milliseconds, nodes...).
bool parse_long(const char* text, long long& value, long long max_value) {
    char* end = nullptr;
    const long long parsed = std::strtoll(text, &end, 10);

    if (end == text || *end != '\0' || parsed < 0 || parsed > max_value) return false;

    value = parsed;
    return true;
}

bool parse_u64(const char* text, std::uint64_t& value) {
    const char* end = text + std::strlen(text);
    const auto parsed = std::from_chars(text, end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

/// "cp 34" or "mate 3" / "mate -2".
void print_score(int score) {
    if (is_mate_score(score)) {
        const int plies = SCORE_MATE - std::abs(score);
        const int moves = (plies + 1) / 2;
        std::printf("mate %d", score > 0 ? moves : -moves);
    } else {
        std::printf("cp %d", score);
    }
}

bool load(Board& board, const std::string& fen) {
    if (board.set_fen(fen)) return true;
    std::fprintf(stderr, "error: invalid FEN: %s\n", fen.c_str());
    return false;
}

int command_perft(int argc, char** argv) {
    int depth = 0;
    if (argc < 3 || !parse_int(argv[2], depth)) {
        std::fprintf(stderr, "error: perft needs a depth\n");
        return 1;
    }

    Board board;
    const std::string fen = argc > 3 ? join_arguments(argc, argv, 3) : std::string(STARTPOS_FEN);
    if (!load(board, fen)) return 1;

    const PerftStats stats = perft_timed(board, depth);

    std::printf("%s\n", board.get_fen().c_str());
    std::printf("depth %d\n", depth);
    std::printf("nodes %llu\n", static_cast<unsigned long long>(stats.nodes));
    std::printf("time  %.3f s\n", stats.seconds);
    std::printf("nps   %llu\n", static_cast<unsigned long long>(stats.nps()));

    return 0;
}

int command_divide(int argc, char** argv) {
    int depth = 0;
    if (argc < 3 || !parse_int(argv[2], depth)) {
        std::fprintf(stderr, "error: divide needs a depth\n");
        return 1;
    }

    Board board;
    const std::string fen = argc > 3 ? join_arguments(argc, argv, 3) : std::string(STARTPOS_FEN);
    if (!load(board, fen)) return 1;

    perft_divide(board, depth, std::cout);
    return 0;
}

int command_suite(int argc, char** argv) {
    int override_depth = -1;
    if (argc > 2 && !parse_int(argv[2], override_depth)) {
        std::fprintf(stderr, "error: invalid depth\n");
        return 1;
    }

    std::printf("%-10s %3s %14s %14s  %-4s %9s %10s\n", "position", "d", "nodes", "expected",
                "ok", "time", "nps");
    std::printf("%s\n", std::string(76, '-').c_str());

    int passed = 0;
    double total_seconds = 0.0;
    std::uint64_t total_nodes = 0;

    for (int i = 0; i < SUITE_SIZE; ++i) {
        const PerftCase& test = SUITE[i];
        const int depth = override_depth >= 0 ? override_depth : test.default_depth;

        if (depth > test.max_depth) {
            std::fprintf(stderr, "error: depth %d not available for %s (max %d)\n", depth,
                         test.name, test.max_depth);
            return 1;
        }

        Board board;
        if (!board.set_fen(test.fen)) {
            std::fprintf(stderr, "error: suite position %s is invalid\n", test.name);
            return 1;
        }

        const PerftStats stats = perft_timed(board, depth);
        total_seconds += stats.seconds;
        total_nodes += stats.nodes;

        const std::uint64_t expected = test.counts[depth];
        const bool ok = stats.nodes == expected;
        if (ok) ++passed;

        std::printf("%-10s %3d %14llu %14llu  %-4s %8.3fs %10llu\n", test.name, depth,
                    static_cast<unsigned long long>(stats.nodes),
                    static_cast<unsigned long long>(expected), ok ? "ok" : "FAIL",
                    stats.seconds, static_cast<unsigned long long>(stats.nps()));
    }

    const double aggregate_nps = total_seconds > 0.0 ? total_nodes / total_seconds : 0.0;
    std::printf("%s\n", std::string(76, '-').c_str());
    std::printf("%d/%d positions passed, %llu nodes in %.3f s (%.0f knps)\n", passed, SUITE_SIZE,
                static_cast<unsigned long long>(total_nodes), total_seconds, aggregate_nps / 1000.0);

    return passed == SUITE_SIZE ? 0 : 1;
}

int command_bench(int argc, char** argv) {
    int override_depth = -1;
    if (argc > 2 && !parse_int(argv[2], override_depth)) {
        std::fprintf(stderr, "error: invalid depth\n");
        return 1;
    }

    struct BenchCase {
        const char* name;
        const char* fen;
        int depth;
    };

    const BenchCase cases[] = {
        {"startpos", STARTPOS_FEN, 5},
        {"kiwipete", SUITE[1].fen, 4},
        {"position4", SUITE[3].fen, 4},
        {"position6", SUITE[5].fen, 4},
    };

    double total_seconds = 0.0;
    std::uint64_t total_nodes = 0;

    std::printf("%-10s %3s %14s %9s %12s\n", "position", "d", "nodes", "time", "nps");
    std::printf("%s\n", std::string(54, '-').c_str());

    for (const BenchCase& test : cases) {
        const int depth = override_depth >= 0 ? override_depth : test.depth;

        Board board;
        if (!board.set_fen(test.fen)) {
            std::fprintf(stderr, "error: invalid bench FEN\n");
            return 1;
        }

        const PerftStats stats = perft_timed(board, depth);
        total_seconds += stats.seconds;
        total_nodes += stats.nodes;

        std::printf("%-10s %3d %14llu %8.3fs %12llu\n", test.name, depth,
                    static_cast<unsigned long long>(stats.nodes), stats.seconds,
                    static_cast<unsigned long long>(stats.nps()));
    }

    std::printf("%s\n", std::string(54, '-').c_str());
    const double nps = total_seconds > 0.0 ? total_nodes / total_seconds : 0.0;
    std::printf("total      %3s %14llu %8.3fs %12.0f\n", "-",
                static_cast<unsigned long long>(total_nodes), total_seconds, nps);

    return 0;
}

int command_eval(int argc, char** argv) {
    Board board;
    const std::string fen =
        argc > 2 ? join_arguments(argc, argv, 2) : std::string(STARTPOS_FEN);
    if (!load(board, fen)) return 1;

    const int stm = evaluate(board);
    const int white = board.side_to_move() == Color::White ? stm : -stm;

    std::printf("%s\n", board.get_fen().c_str());
    std::printf("side to move  %s\n", board.side_to_move() == Color::White ? "white" : "black");
    std::printf("eval (stm)    %+d cp\n", stm);
    std::printf("eval (white)  %+d cp\n", white);
    std::printf("key           %016llx\n", static_cast<unsigned long long>(board.key()));

    return 0;
}

/// `search depth <n>` and `movetime <ms>` share everything but the limit.
int command_search(int argc, char** argv, bool timed) {
    if (argc < 3) {
        std::fprintf(stderr, "error: %s needs a %s\n", argv[1], timed ? "time in ms" : "depth");
        return 1;
    }

    SearchLimits limits;
    if (timed) {
        long long ms = 0;
        if (!parse_long(argv[2], ms, 3'600'000) || ms == 0) {
            std::fprintf(stderr, "error: invalid time '%s' (needs at least 1 ms)\n", argv[2]);
            return 1;
        }
        limits.movetime_ms = ms;
    } else {
        int depth = 0;
        // depth 0 is a valid perft request but not a search request: it would
        // mean "no depth limit", i.e. search forever.
        if (!parse_int(argv[2], depth) || depth == 0) {
            std::fprintf(stderr, "error: invalid depth '%s' (needs at least 1)\n", argv[2]);
            return 1;
        }
        limits.depth = depth;
    }

    Board board;
    const std::string fen =
        argc > 3 ? join_arguments(argc, argv, 3) : std::string(STARTPOS_FEN);
    if (!load(board, fen)) return 1;

    TranspositionTable tt(DEFAULT_HASH_MB);
    Search search(board, tt);

    std::printf("%s\n", board.get_fen().c_str());

    const auto on_iteration = [](const SearchResult& r) {
        std::printf("info depth %d seldepth %d score ", r.depth, r.seldepth);
        print_score(r.score);
        std::printf(" nodes %llu nps %llu time %.3f pv",
                    static_cast<unsigned long long>(r.nodes),
                    static_cast<unsigned long long>(r.nps()), r.seconds);
        for (const Move m : r.pv) std::printf(" %s", to_uci(m).c_str());
        std::printf("\n");
        std::fflush(stdout);
    };

    const SearchResult result = search.go(limits, on_iteration);

    std::printf("bestmove %s\n", to_uci(result.best).c_str());
    std::printf("depth %d score ", result.depth);
    print_score(result.score);
    std::printf(" nodes %llu time %.3f nps %llu%s\n",
                static_cast<unsigned long long>(result.nodes), result.seconds,
                static_cast<unsigned long long>(result.nps()),
                result.aborted ? " (aborted)" : "");

    // A stalemate or a position that is already mate has no move to play.
    if (!result.best.is_ok()) {
        std::printf("%s\n", board.in_check() ? "checkmate" : "stalemate");
    }

    return 0;
}

int command_datagen(int argc, char** argv) {
    if (argc < 5 || argc > 6) {
        std::fprintf(stderr,
                     "error: datagen needs <games> <nodes_per_move> <output_file> [threads]\n");
        return 1;
    }

    std::uint64_t games = 0;
    std::uint64_t nodes_per_move = 0;
    if (!parse_u64(argv[2], games) || games == 0 || !parse_u64(argv[3], nodes_per_move) ||
        nodes_per_move == 0) {
        std::fprintf(stderr, "error: games and nodes_per_move must be positive integers\n");
        return 1;
    }

    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    if (argc == 6) {
        std::uint64_t parsed_threads = 0;
        if (!parse_u64(argv[5], parsed_threads) || parsed_threads == 0 ||
            parsed_threads > std::numeric_limits<unsigned>::max()) {
            std::fprintf(stderr, "error: threads must be a positive integer\n");
            return 1;
        }
        threads = static_cast<unsigned>(parsed_threads);
    }

    return run_datagen(games, nodes_per_move, argv[4], threads) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    // No arguments means a GUI (or a user) wants the engine on stdin/stdout.
    if (argc < 2) {
        UCI uci;
        return uci.run();
    }

    const char* command = argv[1];

    if (std::strcmp(command, "uci") == 0) {
        UCI uci;
        return uci.run();
    }
    if (std::strcmp(command, "perft") == 0) return command_perft(argc, argv);
    if (std::strcmp(command, "divide") == 0) return command_divide(argc, argv);
    if (std::strcmp(command, "suite") == 0) return command_suite(argc, argv);
    if (std::strcmp(command, "bench") == 0) return command_bench(argc, argv);
    if (std::strcmp(command, "eval") == 0) return command_eval(argc, argv);
    if (std::strcmp(command, "search") == 0) return command_search(argc, argv, false);
    if (std::strcmp(command, "movetime") == 0) return command_search(argc, argv, true);
    if (std::strcmp(command, "datagen") == 0) return command_datagen(argc, argv);
    if (std::strcmp(command, "help") == 0 || std::strcmp(command, "--help") == 0 ||
        std::strcmp(command, "-h") == 0) {
        print_usage();
        return 0;
    }

    std::fprintf(stderr, "error: unknown command '%s'\n\n", command);
    print_usage();
    return 1;
}
