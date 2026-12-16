#include "search.hpp"

#include "eval.hpp"
#include "movegen.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

namespace uc {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int ORDER_TT = 1'000'000;
constexpr int ORDER_CAPTURE = 900'000;
constexpr int ORDER_PROMOTION = 800'000;
constexpr int ORDER_KILLER_1 = 700'000;
constexpr int ORDER_KILLER_2 = 699'999;
constexpr int ORDER_COUNTERMOVE = 699'998;
constexpr int HISTORY_MAX = 16'000;
constexpr int ORDER_BAD_CAPTURE = -100'000;

/// Piece values used only for move ordering, deliberately crude.
constexpr std::array<int, PIECE_TYPE_NB> ORDER_VALUE = {0, 100, 320, 330, 500, 900, 20000};

constexpr int LMR_MAX_DEPTH = 64;
constexpr int LMR_MAX_MOVES = 64;

/// Smooth logarithmic reduction table for Late Move Reductions.
std::array<std::array<int, LMR_MAX_MOVES>, LMR_MAX_DEPTH> make_lmr_table() noexcept {
    std::array<std::array<int, LMR_MAX_MOVES>, LMR_MAX_DEPTH> table{};
    for (int d = 3; d < LMR_MAX_DEPTH; ++d) {
        for (int m = 4; m < LMR_MAX_MOVES; ++m) {
            const double raw =
                0.75 + std::log(static_cast<double>(d)) * std::log(static_cast<double>(m)) / 2.25;
            table[static_cast<std::size_t>(d)][static_cast<std::size_t>(m)] =
                std::clamp(static_cast<int>(raw), 1, 8);
        }
    }
    return table;
}

const auto LMR_TABLE = make_lmr_table();

int lmr_reduction(int depth, int move_index) noexcept {
    const int d = std::min(depth, LMR_MAX_DEPTH - 1);
    const int m = std::min(move_index, LMR_MAX_MOVES - 1);
    return LMR_TABLE[static_cast<std::size_t>(d)][static_cast<std::size_t>(m)];
}

/// Mate scores are stored in the table with the ply removed, so the same entry
/// keeps its meaning when it is reached at a different distance from the root.
constexpr int value_to_tt(int value, int ply) noexcept {
    if (value >= SCORE_MATE_THRESHOLD) return value + ply;
    if (value <= -SCORE_MATE_THRESHOLD) return value - ply;
    return value;
}

constexpr int value_from_tt(int value, int ply) noexcept {
    if (value >= SCORE_MATE_THRESHOLD) return value - ply;
    if (value <= -SCORE_MATE_THRESHOLD) return value + ply;
    return value;
}

/// Orders `items[first..last)` descending by score with a selection sort, so the
/// move loop can stop as soon as alpha-beta cuts.
template <typename T>
void pick_best(T* items, int first, int last) noexcept {
    int best = first;
    for (int i = first + 1; i < last; ++i) {
        if (items[i].score > items[best].score) best = i;
    }
    if (best != first) std::swap(items[first], items[best]);
}

}  // namespace

bool is_repetition(const std::vector<std::uint64_t>& keys, int halfmove_clock) noexcept {
    const int size = static_cast<int>(keys.size());
    if (size < 3) return false;

    // `keys.back()` is the current position.  A repetition is only possible an
    // even number of plies back, and never further back than the last
    // irreversible move (halfmove clock).
    const std::uint64_t current = keys.back();
    const int limit = std::min(halfmove_clock, size - 1);

    for (int distance = 2; distance <= limit; distance += 2) {
        const std::size_t index = static_cast<std::size_t>(size - 1 - distance);
        if (keys[index] == current) return true;
    }

    return false;
}

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

Search::Search(Board& board, TranspositionTable& tt) noexcept : board_(board), tt_(tt) {}

double Search::elapsed_seconds() const {
    return std::chrono::duration<double>(Clock::now() - start_).count();
}

bool Search::check_limits() {
    if (stop_) return true;

    if (external_stop_ != nullptr && external_stop_->load(std::memory_order_relaxed)) {
        stop_ = true;
        return true;
    }

    if (limits_.node_limit != 0 && nodes_ >= limits_.node_limit) stop_ = true;

    // Check the clock periodically, but keep external stops and node limits
    // exact. This bounds hard-time overshoot without reading the clock per node.
    if (!stop_ && limits_.movetime_ms > 0 && (nodes_ & 63) == 0) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start_)
                            .count();
        if (ms >= limits_.movetime_ms) stop_ = true;
    }

    return stop_;
}

bool Search::in_repetition(int ply) const {
    (void)ply;
    return is_repetition(key_stack_, board_.halfmove_clock());
}

void Search::update_pv(int ply, Move m) {
    pv_[ply][ply] = m;

    const int child_len = pv_len_[ply + 1];
    for (int i = 0; i < child_len; ++i) pv_[ply][ply + 1 + i] = pv_[ply + 1][ply + 1 + i];

    pv_len_[ply] = child_len + 1;
}

int Search::score_move(Move m, Move tt_move, int ply) const {
    if (m == tt_move) return ORDER_TT;

    const Piece mover = board_.piece_on(m.from());
    const Piece victim = m.is_en_passant()
                             ? make_piece(~board_.side_to_move(), PieceType::Pawn)
                             : board_.piece_on(m.to());

    if (victim != Piece::None) {
        // MVV-LVA: grab the most valuable victim with the least valuable
        // attacker, so QxP is tried after PxQ.  Losing captures (SEE < 0) are
        // demoted below quiet moves so refutations happen earlier.
        const int mvv_lva = ORDER_VALUE[static_cast<int>(type_of(victim))] -
                            ORDER_VALUE[static_cast<int>(type_of(mover))];
        return board_.see_ge(m, 0) ? ORDER_CAPTURE + mvv_lva : ORDER_BAD_CAPTURE + mvv_lva;
    }

    if (m.is_promotion()) {
        return ORDER_PROMOTION + ORDER_VALUE[static_cast<int>(m.promotion_type())];
    }

    if (m == killers_[ply][0]) return ORDER_KILLER_1;
    if (m == killers_[ply][1]) return ORDER_KILLER_2;

    if (ply > 0 && move_stack_[ply - 1].is_ok()) {
        const Move prev = move_stack_[ply - 1];
        if (m == countermoves_[static_cast<int>(prev.from())][static_cast<int>(prev.to())]) {
            return ORDER_COUNTERMOVE;
        }
    }

    return history_[static_cast<int>(m.from())][static_cast<int>(m.to())];
}

int Search::search(int depth, int alpha, int beta, int ply, bool pv_node, bool allow_null) {
    pv_len_[ply] = 0;

    if (depth <= 0) return qsearch(alpha, beta, ply);

    if (check_limits()) return 0;

    ++nodes_;

    if (ply > 0 && (in_repetition(ply) || board_.halfmove_clock() >= 100)) return 0;
    if (ply >= MAX_PLY - 1) return evaluate(board_);
    if (ply > seldepth_) seldepth_ = ply;

    // Mate distance pruning: we cannot mate faster than one ply from here, and
    // a mate already proven at the parent makes this node irrelevant.
    alpha = std::max(alpha, mated_in(ply));
    beta = std::min(beta, mate_in(ply + 1));
    if (alpha >= beta) return alpha;

    const bool in_check = board_.in_check();
    if (in_check) ++depth;  // check extension

    const std::uint64_t key = board_.key();
    const TTProbe tte = tt_.probe(key);
    const Move tt_move = tte.found ? tte.move : Move::none();

    if (tte.found && !pv_node && tte.depth >= depth) {
        const int bound = value_from_tt(tte.value, ply);
        const bool usable = tte.flag == TTFlag::Exact ||
                            (tte.flag == TTFlag::Lower && bound >= beta) ||
                            (tte.flag == TTFlag::Upper && bound <= alpha);
        if (usable) return bound;
    }

    const Color us = board_.side_to_move();
    const int static_eval = in_check ? -SCORE_INFINITE : evaluate(board_);
    eval_stack_[ply] = static_eval;
    const bool improving = ply < 2 || static_eval > eval_stack_[ply - 2];

    // Razoring: when far below alpha at low depth, drop straight to qsearch.
    if (!pv_node && !in_check && depth <= 2 && !is_mate_score(alpha) &&
        static_eval + 250 * depth <= alpha) {
        const int r_score = qsearch(alpha, beta, ply);
        if (stop_) return 0;
        if (r_score <= alpha) return r_score;
    }

    // Reverse Futility Pruning (static null move pruning): when static eval
    // clears beta by a depth-scaled margin, prune immediately.
    if (!pv_node && !in_check && depth <= 6 && !is_mate_score(beta) &&
        static_eval - 85 * depth >= beta) {
        return static_eval;
    }

    // Null Move Pruning: if passing the turn still beats beta at reduced depth,
    // the position is strong enough to prune.  Skipped in PV nodes, in check,
    // after another null move, or in pawn-only endgames where zugzwang lurks.
    if (!pv_node && !in_check && depth >= 3 && allow_null &&
        board_.has_non_pawn_material(us) && !is_mate_score(beta) && static_eval >= beta) {
        const int r = depth >= 6 ? 3 : 2;
        move_stack_[ply] = Move::none();
        board_.make_null_move();
        key_stack_.push_back(board_.key());
        const int null_score =
            -search(depth - 1 - r, -beta, -beta + 1, ply + 1, false, false);
        key_stack_.pop_back();
        board_.unmake_null_move();

        if (stop_) return 0;
        if (null_score >= beta) return is_mate_score(null_score) ? beta : null_score;
    }

    const bool futile_node = !pv_node && !in_check && depth <= 3 && !is_mate_score(alpha) &&
                             static_eval + 120 * depth <= alpha;

    MoveList moves;
    generate_pseudo_legal(board_, moves);

    std::array<ScoredMove, MAX_MOVES> scored{};
    int count = 0;
    for (const Move m : moves) scored[count++] = ScoredMove{m, score_move(m, tt_move, ply)};

    const std::uint64_t their_king = board_.pieces(~us, PieceType::King);

    std::array<Move, MAX_MOVES> quiet_tried{};
    int quiet_count = 0;

    int best = -SCORE_INFINITE;
    Move best_move = Move::none();
    int legal = 0;
    TTFlag flag = TTFlag::Upper;

    for (int i = 0; i < count; ++i) {
        pick_best(scored.data(), i, count);
        const Move m = scored[i].move;

        // A move that captures the king can never be legal; skipping it before
        // make_move() also keeps the "king always present" invariant.
        if ((square_bb(m.to()) & their_king) != 0) continue;

        const bool is_capture = m.is_en_passant() || board_.piece_on(m.to()) != Piece::None;
        const bool is_quiet = !is_capture && !m.is_promotion();

        board_.make_move(m);
        if (board_.in_check(us)) {
            board_.unmake_move(m);
            continue;
        }

        const bool gives_check = board_.in_check();

        if (!pv_node && !in_check && depth <= 4 && is_quiet && !gives_check &&
            quiet_count >= 3 + depth * depth) {
            board_.unmake_move(m);
            continue;
        }

        // Futility pruning: once at least one legal move is searched, skip
        // non-checking quiet moves that cannot realistically raise alpha.
        if (futile_node && legal > 0 && is_quiet && !gives_check) {
            board_.unmake_move(m);
            continue;
        }

        ++legal;

        if (ply == 0 && on_currmove_ != nullptr && *on_currmove_) {
            const auto ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start_)
                    .count();
            if (ms >= 1000) (*on_currmove_)(root_depth_, m, legal);
        }

        move_stack_[ply] = m;
        const int new_depth = depth - 1;
        int score = 0;

        key_stack_.push_back(board_.key());
        if (legal == 1) {
            score = -search(new_depth, -beta, -alpha, ply + 1, pv_node, true);
        } else {
            // Late Move Reductions: quiet moves late in the list are tried at
            // reduced depth with a null window, and re-searched if they surprise.
            int reduction = 0;
            if (depth >= 3 && legal > 3 && is_quiet && !in_check && !gives_check &&
                (!pv_node || depth >= 5)) {
                const Move prev = ply > 0 ? move_stack_[ply - 1] : Move::none();
                const bool is_countermove =
                    ply > 0 && prev.is_ok() &&
                    m == countermoves_[static_cast<int>(prev.from())][static_cast<int>(prev.to())];
                reduction = lmr_reduction(depth, legal);
                if (!pv_node && !improving) ++reduction;
                if (m == killers_[ply][0] || m == killers_[ply][1] || is_countermove) {
                    --reduction;
                }
                reduction = std::clamp(reduction, 1, new_depth - 1);
            }

            score = -search(new_depth - reduction, -alpha - 1, -alpha, ply + 1, false, true);

            if (reduction > 0 && score > alpha && !stop_) {
                score = -search(new_depth, -alpha - 1, -alpha, ply + 1, false, true);
            }

            // Principal Variation Search: re-search with the full window only
            // when a non-PV move improves alpha inside a PV node.
            if (pv_node && score > alpha && score < beta && !stop_) {
                score = -search(new_depth, -beta, -alpha, ply + 1, true, true);
            }
        }
        key_stack_.pop_back();
        board_.unmake_move(m);

        if (stop_) return 0;

        if (score > best) {
            best = score;
            best_move = m;

            if (score > alpha) {
                alpha = score;
                flag = TTFlag::Exact;
                if (pv_node) update_pv(ply, m);

                if (alpha >= beta) {
                    flag = TTFlag::Lower;

                    // A quiet move that refutes this node is worth trying early
                    // in sibling nodes at the same ply.
                    if (is_quiet) {
                        if (killers_[ply][0] != m) {
                            killers_[ply][1] = killers_[ply][0];
                            killers_[ply][0] = m;
                        }
                        if (ply > 0 && move_stack_[ply - 1].is_ok()) {
                            const Move prev = move_stack_[ply - 1];
                            countermoves_[static_cast<int>(prev.from())]
                                         [static_cast<int>(prev.to())] = m;
                        }
                        const int bonus = std::min(depth * depth, 400);
                        auto apply_history = [&](Move qm, int delta) {
                            int& slot =
                                history_[static_cast<int>(qm.from())][static_cast<int>(qm.to())];
                            slot += delta - (slot * std::abs(delta)) / HISTORY_MAX;
                        };
                        apply_history(m, bonus);
                        for (int q = 0; q < quiet_count; ++q) {
                            apply_history(quiet_tried[static_cast<std::size_t>(q)], -bonus);
                        }
                    }
                    break;
                }
            }
        }

        if (is_quiet) quiet_tried[static_cast<std::size_t>(quiet_count++)] = m;
    }

    if (legal == 0) return in_check ? mated_in(ply) : 0;

    if (!stop_) tt_.store(key, depth, value_to_tt(best, ply), flag, best_move);

    return best;
}

int Search::qsearch(int alpha, int beta, int ply) {
    if (check_limits()) return 0;

    ++nodes_;

    if (ply >= MAX_PLY - 1) return evaluate(board_);
    if (ply > 0 && (in_repetition(ply) || board_.halfmove_clock() >= 100)) return 0;
    if (ply > seldepth_) seldepth_ = ply;

    const bool in_check = board_.in_check();

    // Stand pat: even after the opponent's best capture we are allowed to do
    // nothing, so the static score is a lower bound - unless we are in check,
    // where "doing nothing" is not an option.
    int best = in_check ? mated_in(ply) : evaluate(board_);

    if (!in_check) {
        if (best >= beta) return best;
        if (best > alpha) alpha = best;
    }

    const std::uint64_t key = board_.key();
    const TTProbe tte = tt_.probe(key);
    const Move tt_move = tte.found ? tte.move : Move::none();

    std::array<ScoredMove, MAX_MOVES> scored{};
    int count = 0;

    if (in_check) {
        MoveList legal;
        generate_legal(board_, legal);
        for (const Move m : legal) scored[count++] = ScoredMove{m, score_move(m, tt_move, ply)};
    } else {
        MoveList pseudo;
        generate_pseudo_legal(board_, pseudo);
        for (const Move m : pseudo) {
            const bool capture = m.is_en_passant() || board_.piece_on(m.to()) != Piece::None;
            if (capture || m.is_promotion()) {
                scored[count++] = ScoredMove{m, score_move(m, tt_move, ply)};
            }
        }
    }

    const Color us = board_.side_to_move();
    const std::uint64_t their_king = board_.pieces(~us, PieceType::King);

    for (int i = 0; i < count; ++i) {
        pick_best(scored.data(), i, count);
        const Move m = scored[i].move;

        if ((square_bb(m.to()) & their_king) != 0) continue;

        // Prune losing captures in quiescence search via SEE.
        if (!in_check && !m.is_promotion() && !board_.see_ge(m, 0)) continue;

        board_.make_move(m);
        if (board_.in_check(us)) {
            board_.unmake_move(m);
            continue;
        }

        key_stack_.push_back(board_.key());
        const int score = -qsearch(-beta, -alpha, ply + 1);
        key_stack_.pop_back();
        board_.unmake_move(m);

        if (stop_) return 0;

        if (score > best) {
            best = score;
            if (score > alpha) {
                alpha = score;
                if (alpha >= beta) break;
            }
        }
    }

    return best;
}

SearchResult Search::go(const SearchLimits& limits, const InfoCallback& on_iteration,
                           const CurrmoveCallback& on_currmove) {
    limits_ = limits;
    start_ = Clock::now();
    nodes_ = 0;
    stop_ = false;
    seldepth_ = 0;
    on_currmove_ = &on_currmove;
    root_depth_ = 0;

    std::fill(std::begin(pv_len_), std::end(pv_len_), 0);
    std::fill(std::begin(move_stack_), std::end(move_stack_), Move::none());
    for (auto& killer_pair : killers_) {
        killer_pair[0] = Move::none();
        killer_pair[1] = Move::none();
    }
    std::fill(&countermoves_[0][0], &countermoves_[0][0] + SQUARE_NB * SQUARE_NB, Move::none());
    for (auto& row : history_) {
        for (int& slot : row) slot /= 2;
    }

    tt_.new_search();

    key_stack_.clear();
    key_stack_.insert(key_stack_.end(), game_keys_.begin(), game_keys_.end());
    key_stack_.push_back(board_.key());

    SearchResult result;

    // Establish that there is something to search, and have a legal fallback
    // move in case the very first iteration runs out of time.
    MoveList root_moves;
    generate_legal(board_, root_moves);
    if (root_moves.empty()) {
        result.score = board_.in_check() ? mated_in(0) : 0;
        result.seconds = elapsed_seconds();
        return result;
    }
    result.best = root_moves[0];

    const int max_depth =
        limits.depth > 0 ? std::min(limits.depth, MAX_PLY - 2) : MAX_PLY - 2;

    int prev_score = 0;

    for (int depth = 1; depth <= max_depth; ++depth) {
        root_depth_ = depth;
        int alpha = -SCORE_INFINITE;
        int beta = SCORE_INFINITE;
        int delta = 35;

        if (depth >= 4 && !is_mate_score(prev_score)) {
            alpha = std::max(-SCORE_INFINITE, prev_score - delta);
            beta = std::min(SCORE_INFINITE, prev_score + delta);
        }

        int score = 0;
        while (true) {
            score = search(depth, alpha, beta, 0, true, true);
            if (stop_) break;

            if (alpha == -SCORE_INFINITE && beta == SCORE_INFINITE) break;

            if (score <= alpha) {
                if (alpha > -SCORE_INFINITE) beta = (alpha + beta) / 2;
                alpha = std::max(-SCORE_INFINITE, score - delta);
                if (alpha <= -SCORE_MATE_THRESHOLD) alpha = -SCORE_INFINITE;
            } else if (score >= beta) {
                beta = std::min(SCORE_INFINITE, score + delta);
                if (beta >= SCORE_MATE_THRESHOLD) beta = SCORE_INFINITE;
            } else {
                break;
            }

            delta += delta / 2 + 15;
            if (delta >= 500) {
                alpha = -SCORE_INFINITE;
                beta = SCORE_INFINITE;
            }
        }

        // The iteration was cut short: its result is meaningless, so keep the
        // best move from the last completed iteration.
        if (stop_) break;

        result.score = score;
        result.depth = depth;
        result.seldepth = seldepth_;
        result.nodes = nodes_;
        result.seconds = elapsed_seconds();
        result.hashfull = tt_.hashfull();
        result.aborted = false;

        if (pv_len_[0] > 0) {
            result.best = pv_[0][0];
            result.pv.assign(pv_[0], pv_[0] + pv_len_[0]);
        }

        prev_score = score;

        if (on_iteration) on_iteration(result);

        // A mate is proven; going deeper can only find a shorter one, and this
        // test catches that too.  `go infinite` keeps going until stopped, as
        // the protocol asks.
        if (!limits_.infinite && is_mate_score(score) &&
            SCORE_MATE - std::abs(score) <= depth) {
            break;
        }

        // Do not start another iteration once the soft budget has elapsed.
        // The hard limit above remains the safety cap for an active iteration.
        if (limits_.soft_movetime_ms > 0) {
            const auto ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start_)
                    .count();
            if (ms >= limits_.soft_movetime_ms) break;
        }
    }

    on_currmove_ = nullptr;
    result.nodes = nodes_;
    result.seconds = elapsed_seconds();
    result.hashfull = tt_.hashfull();
    result.aborted = stop_;

    return result;
}

}  // namespace uc
