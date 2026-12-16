// ---------------------------------------------------------------------------
// Isolani - search tests.
//
// Two kinds of checks:
//
//   * facts about chess that are verified independently of the search code by
//     a tiny exhaustive verifier built only on the (perft-proven) move
//     generator: "this position really is mate in 1", "this move really forces
//     mate in 2", "the returned move really delivers checkmate";
//   * search contract: iterative deepening, quiescence, draw detection, time
//     and node limits, and the board being restored exactly.
// ---------------------------------------------------------------------------

#include "board.hpp"
#include "eval.hpp"
#include "movegen.hpp"
#include "search.hpp"
#include "tt.hpp"
#include "types.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using namespace uc;

namespace {

int checks = 0;
int failures = 0;

void check(bool cond, const std::string& what) {
    ++checks;
    if (!cond) {
        ++failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

constexpr const char* STARTPOS =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

Move parse_uci(const std::string& text) {
    const Square from = parse_square(std::string_view(text).substr(0, 2));
    const Square to = parse_square(std::string_view(text).substr(2, 2));
    if (text.size() >= 5) {
        return Move(from, to, MoveFlag::Promotion, piece_type_from_char(text[4]));
    }
    return Move(from, to);
}

// ---------------------------------------------------------------------------
// Independent mate verifier
//
// No search code is involved: it just walks the legal move tree with the move
// generator and checks for positions with no legal reply while in check.
// ---------------------------------------------------------------------------

bool is_checkmate(Board& b) {
    MoveList moves;
    generate_legal(b, moves);
    return moves.empty() && b.in_check();
}

/// Is there a legal move that checkmates immediately?
bool has_mate_in_1(Board& b) {
    MoveList moves;
    generate_legal(b, moves);

    for (const Move m : moves) {
        b.make_move(m);
        const bool mate = is_checkmate(b);
        b.unmake_move(m);
        if (mate) return true;
    }
    return false;
}

/// Every first move that forces checkmate in exactly two moves: after it, every
/// legal reply leaves the opponent of the mover with a mate in 1.
std::vector<Move> mating_first_moves(Board& b) {
    std::vector<Move> result;

    MoveList moves;
    generate_legal(b, moves);

    for (const Move m : moves) {
        b.make_move(m);

        MoveList replies;
        generate_legal(b, replies);
        bool forced = !replies.empty();  // an immediate mate is mate in 1, not 2

        for (const Move r : replies) {
            b.make_move(r);
            const bool mate_next = has_mate_in_1(b);
            b.unmake_move(r);
            if (!mate_next) {
                forced = false;
                break;
            }
        }

        b.unmake_move(m);
        if (forced) result.push_back(m);
    }

    return result;
}

// ---------------------------------------------------------------------------
// Helpers around the search
// ---------------------------------------------------------------------------

SearchResult run_search(const std::string& fen, int depth) {
    Board b;
    check(b.set_fen(fen), "parse: " + fen);

    TranspositionTable tt(8);
    Search search(b, tt);

    SearchLimits limits;
    limits.depth = depth;

    const SearchResult result = search.go(limits);

    check(b.get_fen() == fen, "search restores the board: " + fen);
    check(b.ply() == 0, "search leaves the state stack empty: " + fen);
    return result;
}

/// True when every move of the PV is legal when played from `fen`.
bool pv_is_playable(const std::string& fen, const std::vector<Move>& pv) {
    Board b;
    if (!b.set_fen(fen)) return false;

    for (const Move m : pv) {
        MoveList legal;
        generate_legal(b, legal);
        if (std::find(legal.begin(), legal.end(), m) == legal.end()) return false;
        b.make_move(m);
    }
    return true;
}

/// Vertically mirror a FEN (ranks 8..1 <-> 1..8, swap colors, swap side to move).
std::string mirror_fen(const std::string& fen) {
    std::vector<std::string> fields;
    std::size_t pos = 0;
    while (pos < fen.size()) {
        while (pos < fen.size() && fen[pos] == ' ') ++pos;
        if (pos == fen.size()) break;
        const std::size_t start = pos;
        while (pos < fen.size() && fen[pos] != ' ') ++pos;
        fields.push_back(fen.substr(start, pos - start));
    }

    std::vector<std::string> ranks;
    std::size_t r_start = 0;
    for (std::size_t i = 0; i <= fields[0].size(); ++i) {
        if (i == fields[0].size() || fields[0][i] == '/') {
            std::string row = fields[0].substr(r_start, i - r_start);
            for (char& ch : row) {
                if (ch >= 'A' && ch <= 'Z') {
                    ch = static_cast<char>(ch - 'A' + 'a');
                } else if (ch >= 'a' && ch <= 'z') {
                    ch = static_cast<char>(ch - 'a' + 'A');
                }
            }
            ranks.push_back(row);
            r_start = i + 1;
        }
    }

    std::string mirrored_board;
    for (std::size_t i = ranks.size(); i-- > 0;) {
        if (!mirrored_board.empty()) mirrored_board += '/';
        mirrored_board += ranks[i];
    }

    const std::string side = fields[1] == "w" ? "b" : "w";

    std::string castling;
    if (fields[2] == "-") {
        castling = "-";
    } else {
        std::string black_c;
        std::string white_c;
        for (char ch : fields[2]) {
            if (ch == 'K') black_c += 'k';
            if (ch == 'Q') black_c += 'q';
            if (ch == 'k') white_c += 'K';
            if (ch == 'q') white_c += 'Q';
        }
        castling = white_c + black_c;
    }

    std::string ep = fields[3];
    if (ep.size() == 2) {
        ep[1] = static_cast<char>('1' + ('8' - ep[1]));
    }

    return mirrored_board + " " + side + " " + castling + " " + ep + " " + fields[4] + " " +
           fields[5];
}

}  // namespace

int main() {
    // --- mate in 1 ---------------------------------------------------------
    {
        struct MateIn1 {
            const char* name;
            const char* fen;
            const char* move;
        };
        const MateIn1 cases[] = {
            {"scholar", "rnbqkbnr/pppp1ppp/8/4p3/2B1P3/5Q2/PPPP1PPP/RNB1K1NR w KQkq - 0 3",
             "f3f7"},
            {"back rank", "7k/5ppp/8/8/8/8/5PPP/R5K1 w - - 0 1", "a1a8"},
            // Smothered mate: the king is boxed in by its own rook and pawns,
            // and only Nh6-f7 mates.
            {"smothered", "6rk/6pp/7N/8/8/8/8/6K1 w - - 0 1", "h6f7"},
            {"rook hug", "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1", "d1d8"},
        };

        for (const MateIn1& c : cases) {
            Board b;
            check(b.set_fen(c.fen), std::string("parse (") + c.name + ")");
            check(has_mate_in_1(b), std::string("verifier: mate in 1 exists (") + c.name + ")");

            const SearchResult r = run_search(c.fen, 4);
            const Move expected = parse_uci(c.move);

            check(r.best == expected, std::string("mate in 1: plays ") + c.move + " (" + c.name +
                                          "), got " + to_uci(r.best));
            check(r.score == mate_in(1), std::string("mate in 1: score is mate in 1 (") + c.name +
                                             "), got " + std::to_string(r.score));

            b.make_move(r.best);
            check(is_checkmate(b), std::string("mate in 1: the move really mates (") + c.name + ")");
            b.unmake_move(r.best);
        }
    }

    // --- mate in 2 ---------------------------------------------------------
    {
        // Both fixtures were checked by the exhaustive verifier below before
        // the search is allowed to have an opinion about them.
        const char* fens[] = {
            "2k5/r7/8/8/8/5QK1/8/R7 w - - 0 1",
            "5k2/3r4/6K1/8/3R3Q/8/8/8 w - - 0 1",
        };

        for (const char* fen : fens) {
            Board b;
            check(b.set_fen(fen), std::string("parse mate in 2: ") + fen);

            check(!has_mate_in_1(b), std::string("verifier: no mate in 1: ") + fen);
            const std::vector<Move> solutions = mating_first_moves(b);
            check(!solutions.empty(), std::string("verifier: forced mate in 2 exists: ") + fen);

            const SearchResult r = run_search(fen, 5);
            check(r.score == mate_in(3), std::string("mate in 2: score is mate in 2: ") + fen +
                                             " got " + std::to_string(r.score));
            check(std::find(solutions.begin(), solutions.end(), r.best) != solutions.end(),
                  std::string("mate in 2: best move is one of the forcing moves: ") + fen +
                      " got " + to_uci(r.best));
            check(!r.aborted, std::string("mate in 2: search finished: ") + fen);
        }
    }

    // --- material win ------------------------------------------------------
    {
        const SearchResult r = run_search("4k3/8/8/3q4/8/8/3QK3/8 w - - 0 1", 6);
        check(r.best == Move(Square::D2, Square::D5), "free queen: captures the hanging queen, got " +
                                                          to_uci(r.best));
        check(r.score >= 800, "free queen: score reflects a won queen, got " +
                                  std::to_string(r.score));
    }

    // --- quiescence: no poisoned pawn --------------------------------------
    {
        // Rb1xb5?? axb5 loses the rook for a pawn.  A fixed-depth search that
        // stops at the horizon would score Rxb5 as "won a pawn"; the
        // quiescence search must see the recapture even at depth 1.
        const Move poisoned(Square::B1, Square::B5);

        const SearchResult shallow = run_search("r3k3/8/p7/1p6/8/8/8/1R2K3 w - - 0 1", 1);
        check(shallow.best != poisoned,
              "quiescence depth 1: does not take the poisoned pawn, got " + to_uci(shallow.best));

        const SearchResult deeper = run_search("r3k3/8/p7/1p6/8/8/8/1R2K3 w - - 0 1", 4);
        check(deeper.best != poisoned,
              "quiescence depth 4: does not take the poisoned pawn, got " + to_uci(deeper.best));
        check(deeper.score > -400,
              "quiescence: score does not hallucinate a won pawn, got " +
                  std::to_string(deeper.score));

        // Sanity: the capture exists and loses material.
        Board b;
        check(b.set_fen("r3k3/8/p7/1p6/8/8/8/1R2K3 w - - 0 1"), "parse poisoned pawn");
        b.make_move(poisoned);
        check(b.piece_on(Square::B5) == Piece::WhiteRook, "poisoned pawn: rook lands on b5");
        b.unmake_move(poisoned);
    }

    // --- draws: stalemate, checkmate, fifty-move rule ----------------------
    {
        const SearchResult stalemate = run_search("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", 4);
        check(!stalemate.best.is_ok(), "stalemate: no move to play");
        check(stalemate.score == 0, "stalemate: score is 0, got " + std::to_string(stalemate.score));

        const SearchResult mated =
            run_search("rnb1kbnr/pppp1ppp/8/4p3/6Pq/5P2/PPPPP2P/RNBQKBNR w KQkq - 1 3", 4);
        check(!mated.best.is_ok(), "checkmate: no move to play");
        check(mated.score == mated_in(0),
              "checkmate: score is mated in 0, got " + std::to_string(mated.score));

        // Queen vs king is winning... unless the fifty-move counter has run out.
        const SearchResult drawn = run_search("4k3/8/8/8/8/8/8/3QK3 w - - 100 60", 4);
        check(drawn.score == 0,
              "fifty-move rule: halfmove 100 is a draw, got " + std::to_string(drawn.score));
        check(drawn.best.is_ok(), "fifty-move rule: a move is still returned");

        const SearchResult winning = run_search("4k3/8/8/8/8/8/8/3QK3 w - - 90 60", 4);
        check(winning.score > 500,
              "fifty-move rule: still winning at halfmove 90, got " +
                  std::to_string(winning.score));
    }

    // --- repetition detection ----------------------------------------------
    {
        // keys.back() is the current position; a repeat can only be an even
        // number of plies back and inside the reversible window.
        check(!is_repetition({1, 2, 3}, 10), "repetition: all distinct");
        check(is_repetition({1, 2, 1}, 2), "repetition: two plies back");
        check(!is_repetition({1, 2, 1}, 1), "repetition: outside the reversible window");
        check(!is_repetition({1, 2, 3, 1}, 10), "repetition: odd distance cannot repeat");
        check(is_repetition({1, 2, 3, 4, 1}, 4), "repetition: four plies back");
        check(!is_repetition({1, 2, 3, 4, 1}, 3), "repetition: four plies back, window of 3");
        check(is_repetition({7, 8, 9, 8, 9}, 5), "repetition: middle of the list");
        check(!is_repetition({}, 10) && !is_repetition({1}, 10) && !is_repetition({1, 2}, 10),
              "repetition: too short to repeat");
    }

    // --- repetition inside the search --------------------------------------
    {
        // Search a winning queen-vs-king position, then tell the search that
        // the position it just chose (and the position after its move) already
        // occurred earlier in the game.  That move must now score as a draw,
        // so the engine has to pick another winning move.
        Board b;
        check(b.set_fen("4k3/8/8/8/8/8/8/3QK3 w - - 10 20"), "parse repetition search");

        TranspositionTable tt(8);
        Search search(b, tt);

        SearchLimits limits;
        limits.depth = 4;

        const SearchResult first = search.go(limits);
        check(first.best.is_ok() && first.score > 500, "repetition search: winning baseline");

        Board after = b;
        after.make_move(first.best);
        search.set_game_history({b.key(), after.key()});

        const SearchResult second = search.go(limits);
        check(second.best != first.best,
              "repetition search: the repeated move is avoided (was " + to_uci(first.best) + ", now " +
                  to_uci(second.best) + ")");
        check(second.score > 500,
              "repetition search: another win is found, got " + std::to_string(second.score));

        search.clear_game_history();
        const SearchResult third = search.go(limits);
        check(third.best == first.best && third.score == first.score,
              "repetition search: without the history the original move is back");
    }

    // --- iterative deepening, PV, board restoration -------------------------
    {
        std::vector<int> depths;
        Board b;
        check(b.set_fen(STARTPOS), "parse startpos");
        TranspositionTable tt(16);
        Search search(b, tt);

        SearchLimits limits;
        limits.depth = 6;
        const SearchResult r = search.go(limits, [&](const SearchResult& info) {
            depths.push_back(info.depth);
        });

        check(depths.size() == 6, "iterative deepening reports 6 iterations");
        for (std::size_t i = 0; i < depths.size(); ++i) {
            check(depths[i] == static_cast<int>(i) + 1, "iterations are 1..6 in order");
        }
        check(r.depth == 6, "result depth is 6");
        check(r.nodes > 1000, "startpos depth 6 searched a meaningful number of nodes");
        check(r.best.is_ok(), "startpos has a best move");
        check(!r.pv.empty() && r.pv[0] == r.best, "pv starts with the best move");
        check(pv_is_playable(STARTPOS, r.pv), "pv is playable");
        check(b.get_fen() == STARTPOS && b.ply() == 0, "board untouched by the search");
        check(!is_mate_score(r.score), "startpos score is positional, not a mate score");
        check(evaluate(b) == 10, "startpos evaluates to tempo bonus (+10)");

        // Same position again with the same table: the answer must not change.
        const SearchResult again = search.go(limits);
        check(again.best == r.best && again.score == r.score,
              "re-searching with a warm table gives the same answer");
    }

    // --- limits -------------------------------------------------------------
    {
        Board b;
        check(b.set_fen(STARTPOS), "parse startpos (limits)");

        // Node limit: the search must stop early and still return a legal move.
        {
            TranspositionTable tt(8);
            Search search(b, tt);
            SearchLimits limits;
            limits.depth = 10;
            limits.node_limit = 5000;
            const SearchResult r = search.go(limits);
            check(r.best.is_ok(), "node limit: a move is returned");
            check(r.aborted, "node limit: search was aborted");
            check(r.nodes <= limits.node_limit, "node limit: stopping is exact, nodes " +
                                       std::to_string(r.nodes));
        }

        // An external stop must be noticed before the first node, while the
        // precomputed legal fallback still guarantees a move.
        {
            TranspositionTable tt(8);
            Search search(b, tt);
            std::atomic<bool> stop{true};
            search.set_stop_flag(&stop);

            SearchLimits limits;
            limits.depth = 10;
            const SearchResult r = search.go(limits);
            check(r.aborted, "external stop: search aborts immediately");
            check(r.nodes == 0, "external stop: no node searched");
            check(r.best.is_ok(), "external stop: legal fallback move is returned");
        }

        // A completed iteration should consume the soft budget rather than
        // stopping at an arbitrary fraction of it.
        {
            TranspositionTable tt(8);
            Search search(b, tt);
            SearchLimits limits;
            limits.depth = 8;
            limits.soft_movetime_ms = 100;
            limits.movetime_ms = 500;

            const SearchResult r = search.go(limits, [](const SearchResult&) {
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
            });
            check(r.depth >= 2, "soft time: continues through the first 60 ms iteration");
            check(r.best.is_ok(), "soft time: returns a legal move");
        }

        // Time limit: 100 ms, generous wall-clock allowance for slow machines.
        {
            TranspositionTable tt(8);
            Search search(b, tt);
            SearchLimits limits;
            limits.movetime_ms = 100;
            limits.depth = 30;

            const auto start = std::chrono::steady_clock::now();
            const SearchResult r = search.go(limits);
            const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
                                    .count();

            check(r.best.is_ok(), "time limit: a move is returned");
            check(wall < 3.0, "time limit: returned promptly, wall " + std::to_string(wall) + " s");
            check(b.get_fen() == STARTPOS, "time limit: board restored");
        }

        // No limit at all: depth only, zero nodes limit means "disabled".
        {
            TranspositionTable tt(8);
            Search search(b, tt);
            SearchLimits limits;
            limits.depth = 3;
            limits.node_limit = 0;
            limits.movetime_ms = 0;
            const SearchResult r = search.go(limits);
            check(r.best.is_ok() && r.depth == 3, "zero limits are disabled");
        }
    }

    // --- evaluation sanity --------------------------------------------------
    {
        Board w;
        Board bl;
        check(w.set_fen("4k3/8/8/8/8/8/8/3QK3 w - - 0 1"), "parse eval white");
        check(bl.set_fen("4k3/8/8/8/8/8/8/3QK3 b - - 0 1"), "parse eval black");
        check(evaluate(w) > 500, "eval: white to move is winning");
        check(evaluate(bl) < -500, "eval: black to move is losing by the same amount");
        check(evaluate(w) + evaluate(bl) == 20, "eval: antisymmetric around +10 tempo");

        Board sym_w;
        Board sym_b;
        check(sym_w.set_fen(STARTPOS), "parse symmetric white");
        check(sym_b.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 0 1"),
              "parse symmetric black");
        check(evaluate(sym_w) == 10 && evaluate(sym_b) == 10,
              "eval: symmetric start position equals tempo (+10)");

        Board kk;
        check(kk.set_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1"), "parse bare kings");
        check(evaluate(kk) == 10, "eval: bare kings equals tempo (+10)");

        // Color-mirror symmetry across diverse asymmetric positions.
        const char* mirror_cases[] = {
            "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
            "r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/R3KB1R w KQ - 2 9",
            "2r2rk1/1p1bppbp/p2p1np1/4P3/3N4/2N1B2P/PPP1QPP1/2KR3R b - - 0 14",
            "4k3/2P5/8/3pP3/8/4P3/P3P3/R3K3 w - d6 0 1",
            "3q1rk1/5pbp/6p1/8/8/5N1P/5PP1/3Q1RK1 w - - 0 1",
        };
        for (const char* fen : mirror_cases) {
            Board orig;
            Board mir;
            const std::string mfen = mirror_fen(fen);
            check(orig.set_fen(fen), std::string("eval mirror parse orig: ") + fen);
            check(mir.set_fen(mfen), std::string("eval mirror parse mir: ") + mfen);
            check(evaluate(orig) == evaluate(mir),
                  std::string("eval: mirrored board retains mirrored score for ") + fen + " (" +
                      std::to_string(evaluate(orig)) + " vs " + std::to_string(evaluate(mir)) + ")");
        }

        // Positional knowledge sanity:
        // 1) King safety: exposed king with missing g2 pawn + enemy attackers vs intact shield.
        Board safe_eq;
        Board exp_eq;
        check(safe_eq.set_fen("4rk2/ppp2ppp/8/4q3/8/8/PPP2PPP/3Q1RK1 w - - 0 15"),
              "parse safe_eq");
        check(exp_eq.set_fen("4rk2/ppp2ppp/8/6q1/8/7P/PPP2P2/3Q1RK1 w - - 0 15"),
              "parse exp_eq");
        check(evaluate(safe_eq) > evaluate(exp_eq) + 80,
              "eval: intact king shield outscores exposed castled king");

        // 2) Passed pawn vs blocked pawn on same rank.
        Board passed_p;
        Board blocked_p;
        check(passed_p.set_fen("4k3/8/4P3/8/8/8/8/4K3 w - - 0 1"), "parse passed pawn");
        check(blocked_p.set_fen("4k3/4p3/4P3/8/8/8/8/4K3 w - - 0 1"), "parse blocked pawn");
        check(evaluate(passed_p) > evaluate(blocked_p) + 100,
              "eval: passed pawn scores significantly higher");

        // 3) Connected pawns vs isolated/doubled pawns.
        Board healthy_p;
        Board doubled_iso_p;
        check(healthy_p.set_fen("4k3/8/8/8/8/8/3PP3/4K3 w - - 0 1"), "parse healthy pawns");
        check(doubled_iso_p.set_fen("4k3/8/8/8/8/3P4/3P4/4K3 w - - 0 1"),
              "parse doubled isolated pawns");
        check(evaluate(healthy_p) > evaluate(doubled_iso_p),
              "eval: connected pawns outscore doubled isolated pawns");

        // 4) Rook on open file vs closed file.
        Board open_rook;
        Board closed_rook;
        check(open_rook.set_fen("4k3/p7/8/8/8/8/1P6/3R2K1 w - - 0 1"), "parse open rook");
        check(closed_rook.set_fen("4k3/p2p4/8/8/8/8/1P1P4/3R2K1 w - - 0 1"), "parse closed rook");
        check(evaluate(open_rook) > evaluate(closed_rook),
              "eval: rook on open file outscores rook on closed file");

        // 5) Rook on 7th rank with enemy pawns on 7th / king on 8th.
        Board seventh_rook;
        Board sixth_rook;
        check(seventh_rook.set_fen("6k1/p4pR1/8/8/8/8/5P2/6K1 w - - 0 1"), "parse 7th rank rook");
        check(sixth_rook.set_fen("6k1/p4p2/6R1/8/8/8/5P2/6K1 w - - 0 1"), "parse 6th rank rook");
        check(evaluate(seventh_rook) > evaluate(sixth_rook),
              "eval: rook on 7th rank outscores 6th rank");

        // 6) Middlegame space behind advanced central pawns.
        Board more_space;
        Board less_space;
        check(more_space.set_fen("rnbqkbnr/pppppppp/8/8/2PPP3/8/PP3PPP/RNBQKBNR w KQkq - 0 1"),
              "parse space advanced");
        check(less_space.set_fen(STARTPOS), "parse space start");
        check(evaluate(more_space) > evaluate(less_space),
              "eval: central space behind pawns improves middlegame eval");

        // 7) Connected/supported passed pawns receive a low-phase bonus.
        Board connected_passed;
        Board single_passed;
        check(connected_passed.set_fen("4k3/8/3PP3/8/8/8/8/4K3 w - - 0 1"),
              "parse connected passed pawns");
        check(single_passed.set_fen("4k3/8/8/3P4/8/8/8/4K3 w - - 0 1"),
              "parse single passed pawn");
        check(evaluate(connected_passed) > evaluate(single_passed),
              "eval: connected passed pawns outscore a lone passed pawn");

        // 8) In a pawn ending the king should approach its passed pawn.
        Board king_near;
        Board king_far;
        check(king_near.set_fen("4k3/8/3P4/8/8/8/8/3K4 w - - 0 1"),
              "parse king near passed pawn");
        check(king_far.set_fen("4k3/8/3P4/8/8/8/8/K7 w - - 0 1"),
              "parse king far from passed pawn");
        check(evaluate(king_near) > evaluate(king_far),
              "eval: king near passed pawn outscores king far away");

        // 9) The defending king is penalized when it stays far from an enemy passer.
        Board defend_near;
        Board defend_far;
        check(defend_near.set_fen("4k3/8/3p4/8/8/8/8/3K4 w - - 0 1"),
              "parse defending king near enemy passer");
        check(defend_far.set_fen("4k3/8/3p4/8/8/8/8/K7 w - - 0 1"),
              "parse defending king far from enemy passer");
        check(evaluate(defend_near) > evaluate(defend_far),
              "eval: king proximity to enemy passed pawn reduces the penalty");

        // 10) Tarrasch: a rook behind a passed pawn scores better.
        Board rook_behind;
        Board rook_side;
        check(rook_behind.set_fen("4k3/8/3P4/8/8/8/8/3RK3 w - - 0 1"),
              "parse rook behind passed pawn");
        check(rook_side.set_fen("4k3/8/3P4/8/8/8/8/R3K3 w - - 0 1"),
              "parse rook beside passed pawn");
        check(evaluate(rook_behind) > evaluate(rook_side),
              "eval: rook behind passed pawn follows Tarrasch bonus");
    }

    // --- transposition table basics ----------------------------------------
    {
        TranspositionTable tt(1);
        tt.new_search();

        const Move m(Square::E2, Square::E4);
        tt.store(0x123456789AAULL, 7, 42, TTFlag::Exact, m);

        const TTProbe hit = tt.probe(0x123456789AAULL);
        check(hit.found, "tt: stored entry found");
        check(hit.depth == 7, "tt: depth returned");
        check(hit.value == 42, "tt: value returned");
        check(hit.flag == TTFlag::Exact, "tt: flag returned");
        check(hit.move == m, "tt: move returned");

        check(!tt.probe(0x123456789ABULL).found, "tt: different key misses");

        // hashfull() samples the first 1000 clusters, so fill those explicitly
        // (key i lands in cluster i for keys below the cluster count).
        for (std::uint64_t key = 1; key <= 1000; ++key) {
            tt.store(key, 4, 0, TTFlag::Exact, m);
        }
        const int full = tt.hashfull();
        // 999 of the sampled clusters hold exactly one of their four slots:
        // 999 * 1000 / 4000 = 249.
        check(full == 249, "tt: hashfull counts one of four slots in 999 clusters, got " +
                               std::to_string(full));

        tt.clear();
        check(!tt.probe(0x123456789AAULL).found, "tt: clear empties the table");
        check(tt.hashfull() == 0, "tt: hashfull is 0 after clear");

        // A deeper entry is not overwritten by a shallower one for the same key.
        tt.store(100, 8, 10, TTFlag::Exact, m);
        tt.store(100, 3, 99, TTFlag::Exact, m);
        const TTProbe kept = tt.probe(100);
        check(kept.found && kept.depth == 8 && kept.value == 10, "tt: deeper entry is kept");

        // Same-generation deep entries in a full cluster are protected from shallow overwrites.
        TranspositionTable small_tt(1);
        small_tt.new_search();
        const std::size_t stride = small_tt.cluster_count();
        for (int k = 1; k <= 4; ++k) {
            small_tt.store(static_cast<std::uint64_t>(k) * stride, 6, k * 10, TTFlag::Exact, m);
        }
        const std::uint64_t shallow_key = 5 * stride;
        small_tt.store(shallow_key, 2, 999, TTFlag::Exact, m);
        check(!small_tt.probe(shallow_key).found,
              "tt: full cluster of deep same-gen entries resists depth+2<=slot shallow overwrite");
    }

    if (failures == 0) {
        std::printf("ALL %d SEARCH CHECKS PASSED\n", checks);
        return 0;
    }

    std::printf("%d / %d SEARCH CHECKS FAILED\n", failures, checks);
    return 1;
}
