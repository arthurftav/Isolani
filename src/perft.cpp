#include "perft.hpp"

#include "movegen.hpp"

#include <chrono>
#include <ostream>
#include <vector>

namespace uc {
namespace {

using Clock = std::chrono::steady_clock;

double elapsed_seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

}  // namespace

std::uint64_t perft(Board& board, int depth) {
    if (depth <= 0) return 1;

    MoveList moves;
    generate_legal(board, moves);

    // At the last ply every legal move is worth exactly one leaf, so there is
    // no need to make and unmake them.
    if (depth == 1) return moves.size();

    std::uint64_t nodes = 0;
    for (const Move m : moves) {
        board.make_move(m);
        nodes += perft(board, depth - 1);
        board.unmake_move(m);
    }
    return nodes;
}

PerftStats perft_timed(Board& board, int depth) {
    PerftStats stats;

    const Clock::time_point start = Clock::now();
    stats.nodes = perft(board, depth);
    stats.seconds = elapsed_seconds(start);

    return stats;
}

PerftStats perft_divide(Board& board, int depth, std::ostream& out) {
    struct Entry {
        Move move;
        std::uint64_t nodes;
    };

    std::vector<Entry> entries;
    PerftStats stats;

    const Clock::time_point start = Clock::now();

    if (depth <= 0) {
        stats.nodes = 1;
    } else {
        MoveList moves;
        generate_legal(board, moves);
        entries.reserve(moves.size());

        for (const Move m : moves) {
            board.make_move(m);
            const std::uint64_t nodes = perft(board, depth - 1);
            board.unmake_move(m);

            entries.push_back(Entry{m, nodes});
            stats.nodes += nodes;
        }
    }

    stats.seconds = elapsed_seconds(start);

    for (const Entry& e : entries) {
        out << to_uci(e.move) << ' ' << e.nodes << '\n';
    }
    out << "total " << stats.nodes << '\n';
    out << "time " << stats.seconds << " s\n";
    out << "nps " << static_cast<std::uint64_t>(stats.nps()) << '\n';

    return stats;
}

}  // namespace uc
