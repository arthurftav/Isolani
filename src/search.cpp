#include "search.hpp"

#include "eval.hpp"
#include "movegen.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <thread>

namespace uc {
namespace {

using Clock = std::chrono::steady_clock;

std::int64_t clock_now_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
        .count();
}

constexpr int ORDER_TT = 1'000'000;
constexpr int ORDER_CAPTURE = 900'000;
constexpr int ORDER_PROMOTION = 800'000;
constexpr int ORDER_KILLER_1 = 700'000;
constexpr int ORDER_KILLER_2 = 699'999;
constexpr int ORDER_COUNTERMOVE = 699'998;
constexpr int HISTORY_MAX = 16'000;
constexpr int ORDER_BAD_CAPTURE = -100'000;

std::uint64_t mix_pawn_hash(std::uint64_t value) noexcept {
    value ^= value >> 30;
    value *= UINT64_C(0xbf58476d1ce4e5b9);
    value ^= value >> 27;
    value *= UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31);
}

std::uint64_t pawn_structure_hash(const Board& board) noexcept {
    const std::uint64_t white_pawns =
        board.pieces(Color::White, PieceType::Pawn);
    const std::uint64_t black_pawns =
        board.pieces(Color::Black, PieceType::Pawn);
    return mix_pawn_hash(white_pawns ^ UINT64_C(0x9e3779b97f4a7c15)) ^
           mix_pawn_hash(black_pawns ^ UINT64_C(0xd1b54a32d192ed03));
}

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
                1.0 + std::log(static_cast<double>(d)) * std::log(static_cast<double>(m)) / 2.0;
            table[static_cast<std::size_t>(d)][static_cast<std::size_t>(m)] =
                std::clamp(static_cast<int>(raw), 1, 10);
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

Search::Search(Board& board, TranspositionTable& tt) noexcept
    : board_(board), tt_(tt), cont_hist_(std::make_unique<ContHistoryTable>()) {}

void Search::prepare_search(bool full_reset) noexcept {
    start_time_ns_.store(clock_now_ns(), std::memory_order_relaxed);
    pondering_.store(false, std::memory_order_relaxed);
    search_prepared_.store(true, std::memory_order_release);

    if (full_reset) {
        for (auto& previous_piece : cont_hist_->values) {
            for (auto& previous_to : previous_piece) {
                for (auto& moved_piece : previous_to) {
                    for (int& slot : moved_piece) slot = 0;
                }
            }
        }
    } else {
        for (auto& previous_piece : cont_hist_->values) {
            for (auto& previous_to : previous_piece) {
                for (auto& moved_piece : previous_to) {
                    for (int& slot : moved_piece) slot /= 2;
                }
            }
        }
    }

    std::fill(std::begin(ply_piece_), std::end(ply_piece_), Piece::None);
    std::fill(std::begin(ply_to_), std::end(ply_to_), Square::None);
}

void Search::ponderhit() noexcept {
    if (pondering_.load(std::memory_order_acquire)) {
        start_time_ns_.store(clock_now_ns(), std::memory_order_relaxed);
        pondering_.store(false, std::memory_order_release);
    }
}

double Search::elapsed_seconds() const {
    if (pondering_.load(std::memory_order_acquire)) return 0.0;
    const std::int64_t elapsed_ns =
        clock_now_ns() - start_time_ns_.load(std::memory_order_acquire);
    return std::chrono::duration<double>(std::chrono::nanoseconds(elapsed_ns)).count();
}

bool Search::check_limits() {
    if (stop_) return true;

    if (external_stop_ != nullptr && external_stop_->load(std::memory_order_acquire)) {
        stop_ = true;
        return true;
    }

    if (limits_.node_limit != 0 &&
        nodes_.load(std::memory_order_relaxed) >= limits_.node_limit) {
        stop_ = true;
    }

    // Check the clock periodically, but keep external stops and node limits
    // exact. This bounds hard-time overshoot without reading the clock per node.
    if (!stop_ && !pondering_.load(std::memory_order_acquire) && limits_.movetime_ms > 0 &&
        (nodes_.load(std::memory_order_relaxed) & 63) == 0) {
        const auto elapsed_ns =
            clock_now_ns() - start_time_ns_.load(std::memory_order_acquire);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::nanoseconds(elapsed_ns))
                            .count();
        if (ms >= limits_.movetime_ms) stop_ = true;
    }

    return stop_;
}

bool Search::in_repetition(int ply) const {
    (void)ply;
    return is_repetition(key_stack_, board_.halfmove_clock());
}

int Search::adjust_eval_with_corr(Color us, int raw_eval) const noexcept {
    const std::uint64_t hash = pawn_structure_hash(board_);
    const std::size_t index = static_cast<std::size_t>(hash) & (CORR_HIST_SIZE - 1);
    const int correction = pawn_corr_hist_[static_cast<int>(us)][index];
    return std::clamp(raw_eval + correction / CORR_HIST_GRAIN,
                      -SCORE_MATE_THRESHOLD + 1, SCORE_MATE_THRESHOLD - 1);
}

void Search::update_pawn_corr(Color us, int depth, int diff) noexcept {
    const std::uint64_t hash = pawn_structure_hash(board_);
    const std::size_t index = static_cast<std::size_t>(hash) & (CORR_HIST_SIZE - 1);
    int& slot = pawn_corr_hist_[static_cast<int>(us)][index];
    const int weight = std::min(1 + depth, 16);
    slot = std::clamp((slot * (256 - weight) + diff * CORR_HIST_GRAIN * weight) / 256,
                      -CORR_HIST_MAX, CORR_HIST_MAX);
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

    return history_[static_cast<int>(m.from())][static_cast<int>(m.to())] +
           get_cont_history(ply, mover, m.to());
}

int Search::get_cont_history(int ply, Piece moved_piece, Square to) const noexcept {
    if (ply < 0 || ply >= MAX_PLY + 4 || !is_ok(moved_piece) || !is_ok(to)) return 0;

    int result = 0;
    if (ply >= 1) {
        const int previous = ply - 1;
        const Piece previous_piece = ply_piece_[previous];
        const Square previous_to = ply_to_[previous];
        if (previous_piece != Piece::None && is_ok(previous_piece) && is_ok(previous_to)) {
            result += cont_hist_->at(static_cast<int>(previous_piece))
                              [static_cast<int>(previous_to)]
                              [static_cast<int>(moved_piece)][static_cast<int>(to)];
        }
    }
    if (ply >= 2) {
        const int previous = ply - 2;
        const Piece previous_piece = ply_piece_[previous];
        const Square previous_to = ply_to_[previous];
        if (previous_piece != Piece::None && is_ok(previous_piece) && is_ok(previous_to)) {
            result += cont_hist_->at(static_cast<int>(previous_piece))
                              [static_cast<int>(previous_to)]
                              [static_cast<int>(moved_piece)][static_cast<int>(to)];
        }
    }
    return result;
}

void Search::update_cont_history(int ply, Piece moved_piece, Square to, int bonus) noexcept {
    if (ply < 0 || ply >= MAX_PLY + 4 || !is_ok(moved_piece) || !is_ok(to)) return;

    const int clamped = std::clamp(bonus, -HISTORY_MAX, HISTORY_MAX);
    auto update_slot = [clamped](int& slot) {
        slot += clamped - slot * std::abs(clamped) / HISTORY_MAX;
    };

    if (ply >= 1) {
        const int previous = ply - 1;
        const Piece previous_piece = ply_piece_[previous];
        const Square previous_to = ply_to_[previous];
        if (previous_piece != Piece::None && is_ok(previous_piece) && is_ok(previous_to)) {
            update_slot(cont_hist_->at(static_cast<int>(previous_piece))
                                [static_cast<int>(previous_to)]
                                [static_cast<int>(moved_piece)][static_cast<int>(to)]);
        }
    }
    if (ply >= 2) {
        const int previous = ply - 2;
        const Piece previous_piece = ply_piece_[previous];
        const Square previous_to = ply_to_[previous];
        if (previous_piece != Piece::None && is_ok(previous_piece) && is_ok(previous_to)) {
            update_slot(cont_hist_->at(static_cast<int>(previous_piece))
                                [static_cast<int>(previous_to)]
                                [static_cast<int>(moved_piece)][static_cast<int>(to)]);
        }
    }
}

int Search::search(int depth, int alpha, int beta, int ply, bool pv_node, bool allow_null,
                   Move excluded_move) {
    const bool has_excluded = excluded_move.is_ok();
    pv_len_[ply] = 0;

    if (depth <= 0) return qsearch(alpha, beta, ply);

    if (check_limits()) return 0;

    nodes_.fetch_add(1, std::memory_order_relaxed);

    if (ply > 0 && (in_repetition(ply) || board_.halfmove_clock() >= 100)) return 0;
    if (ply >= MAX_PLY - 1) {
        const int raw_eval = evaluate(board_);
        return board_.in_check()
                   ? raw_eval
                   : adjust_eval_with_corr(board_.side_to_move(), raw_eval);
    }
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

    if (!has_excluded && tte.found && !pv_node && tte.depth >= depth) {
        const int bound = value_from_tt(tte.value, ply);
        const bool usable = tte.flag == TTFlag::Exact ||
                            (tte.flag == TTFlag::Lower && bound >= beta) ||
                            (tte.flag == TTFlag::Upper && bound <= alpha);
        if (usable) return bound;
    }

    if (!tt_move.is_ok() && !in_check && !has_excluded && depth >= 4) --depth;

    const Color us = board_.side_to_move();
    const int raw_eval = in_check ? -SCORE_INFINITE : evaluate(board_);
    const int static_eval = in_check ? -SCORE_INFINITE : adjust_eval_with_corr(us, raw_eval);
    eval_stack_[ply] = static_eval;
    const bool improving = ply < 2 || static_eval > eval_stack_[ply - 2];

    // Razoring: when far below alpha at low depth, drop straight to qsearch.
    if (!has_excluded && !pv_node && !in_check && depth <= 2 && !is_mate_score(alpha) &&
        static_eval + 250 * depth <= alpha) {
        const int r_score = qsearch(alpha, beta, ply);
        if (stop_) return 0;
        if (r_score <= alpha) return r_score;
    }

    // Reverse Futility Pruning (static null move pruning): when static eval
    // clears beta by a depth-scaled margin, prune immediately.
    const int rfp_margin = (improving ? 85 : 60) * depth;
    if (!has_excluded && !pv_node && !in_check && depth <= 6 && !is_mate_score(beta) &&
        static_eval - rfp_margin >= beta) {
        return static_eval;
    }

    // Null Move Pruning: if passing the turn still beats beta at reduced depth,
    // the position is strong enough to prune.  Skipped in PV nodes, in check,
    // after another null move, or in pawn-only endgames where zugzwang lurks.
    if (!has_excluded && !pv_node && !in_check && depth >= 3 && allow_null &&
        board_.has_non_pawn_material(us) && !is_mate_score(beta) && static_eval >= beta) {
        const int r = depth >= 6 ? 3 : 2;
        move_stack_[ply] = Move::none();
        ply_piece_[ply] = Piece::None;
        ply_to_[ply] = Square::None;
        board_.make_null_move();
        key_stack_.push_back(board_.key());
        const int null_score =
            -search(depth - 1 - r, -beta, -beta + 1, ply + 1, false, false);
        key_stack_.pop_back();
        board_.unmake_null_move();

        if (stop_) return 0;
        if (null_score >= beta) return is_mate_score(null_score) ? beta : null_score;
    }

    const int futility_margin = (improving ? 115 : 85) * depth;
    const bool futile_node = !pv_node && !in_check && depth <= 5 && !is_mate_score(alpha) &&
                             static_eval + futility_margin <= alpha;

    MoveList moves;
    generate_pseudo_legal(board_, moves);

    std::array<ScoredMove, MAX_MOVES> scored{};
    int count = 0;
    for (const Move m : moves) scored[count++] = ScoredMove{m, score_move(m, tt_move, ply)};

    const std::uint64_t their_king = board_.pieces(~us, PieceType::King);

    std::array<Move, MAX_MOVES> quiet_tried{};
    std::array<Piece, MAX_MOVES> quiet_pieces{};
    int quiet_count = 0;

    int best = -SCORE_INFINITE;
    Move best_move = Move::none();
    int legal = 0;
    TTFlag flag = TTFlag::Upper;

    for (int i = 0; i < count; ++i) {
        pick_best(scored.data(), i, count);
        const Move m = scored[i].move;

        if (m == excluded_move) continue;

        // A move that captures the king can never be legal; skipping it before
        // make_move() also keeps the "king always present" invariant.
        if ((square_bb(m.to()) & their_king) != 0) continue;

        const bool is_capture = m.is_en_passant() || board_.piece_on(m.to()) != Piece::None;
        const bool is_quiet = !is_capture && !m.is_promotion();
        const bool can_see_prune = !pv_node && ply > 0 && !in_check && depth <= 6 &&
                                   !is_mate_score(alpha) && legal > 0;
        const int see_threshold = is_quiet ? (-20 * depth * depth) : (-85 * depth);
        const bool see_prunable = can_see_prune && !board_.see_ge(m, see_threshold);

        int extension = 0;
        if (ply > 0 && !has_excluded && depth >= 8 && m == tt_move && tte.found &&
            tte.depth >= depth - 3 && tte.flag != TTFlag::Upper &&
            !is_mate_score(tte.value)) {
            board_.make_move(m);
            const bool move_is_legal = !board_.in_check(us);
            board_.unmake_move(m);
            if (!move_is_legal) continue;

            const int tt_val = value_from_tt(tte.value, ply);
            const int singular_beta = tt_val - 2 * depth;
            const int singular_depth = (depth - 1) / 2;
            const int se_score =
                search(singular_depth, singular_beta - 1, singular_beta, ply, false, false, m);
            if (stop_) return 0;

            if (se_score < singular_beta) {
                extension = 1;
                if (!pv_node && se_score < singular_beta - 20) extension = 2;
            } else if (singular_beta >= beta) {
                return singular_beta;
            }
        }

        const Piece moved_piece = board_.piece_on(m.from());
        board_.make_move(m);
        if (board_.in_check(us)) {
            board_.unmake_move(m);
            continue;
        }

        const bool gives_check = board_.in_check();

        if (!pv_node && !in_check && depth <= 4 && is_quiet && !gives_check && legal > 0 &&
            history_[static_cast<int>(m.from())][static_cast<int>(m.to())] +
                    get_cont_history(ply, moved_piece, m.to()) <
                -3500 * depth) {
            board_.unmake_move(m);
            continue;
        }

        if (see_prunable && !gives_check) {
            board_.unmake_move(m);
            continue;
        }

        if (!pv_node && !in_check && depth <= 4 && is_quiet && !gives_check &&
            quiet_count >= (3 + depth * depth) / (improving ? 1 : 2)) {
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

        if (thread_id_ == 0 && ply == 0 && on_currmove_ != nullptr && *on_currmove_) {
            const auto ms = static_cast<std::int64_t>(elapsed_seconds() * 1000.0);
            if (ms >= 1000) (*on_currmove_)(root_depth_, m, legal);
        }

        move_stack_[ply] = m;
        if (is_quiet) {
            ply_piece_[ply] = moved_piece;
            ply_to_[ply] = m.to();
        } else {
            ply_piece_[ply] = Piece::None;
            ply_to_[ply] = Square::None;
        }
        const int new_depth = depth - 1 + extension;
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
                const int total_hist =
                    history_[static_cast<int>(m.from())][static_cast<int>(m.to())] +
                    get_cont_history(ply, moved_piece, m.to());
                if (total_hist < -2500) {
                    ++reduction;
                } else if (total_hist > 4000) {
                    --reduction;
                }
                reduction = std::clamp(reduction, 1, std::max(1, new_depth - 1));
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
        ply_piece_[ply] = Piece::None;
        ply_to_[ply] = Square::None;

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
                        update_cont_history(ply, moved_piece, m.to(), bonus);
                        for (int q = 0; q < quiet_count; ++q) {
                            update_cont_history(ply, quiet_pieces[static_cast<std::size_t>(q)],
                                                quiet_tried[static_cast<std::size_t>(q)].to(),
                                                -bonus);
                        }
                    }
                    break;
                }
            }
        }

        if (is_quiet) {
            quiet_tried[static_cast<std::size_t>(quiet_count)] = m;
            quiet_pieces[static_cast<std::size_t>(quiet_count)] = moved_piece;
            ++quiet_count;
        }
    }

    if (legal == 0) return in_check ? mated_in(ply) : 0;

    if (!stop_ && !has_excluded) {
        if (!in_check && !is_mate_score(best)) {
            const bool is_best_quiet =
                !best_move.is_ok() ||
                (!best_move.is_promotion() && !best_move.is_en_passant() &&
                 board_.piece_on(best_move.to()) == Piece::None);
            if (is_best_quiet &&
                (flag == TTFlag::Exact ||
                 (flag == TTFlag::Lower && best > raw_eval) ||
                 (flag == TTFlag::Upper && best < raw_eval))) {
                update_pawn_corr(us, depth, best - raw_eval);
            }
        }
        tt_.store(key, depth, value_to_tt(best, ply), flag, best_move);
    }

    return best;
}

int Search::qsearch(int alpha, int beta, int ply) {
    if (check_limits()) return 0;

    nodes_.fetch_add(1, std::memory_order_relaxed);

    if (ply >= MAX_PLY - 1) {
        const int raw_eval = evaluate(board_);
        return board_.in_check()
                   ? raw_eval
                   : adjust_eval_with_corr(board_.side_to_move(), raw_eval);
    }
    if (ply > 0 && (in_repetition(ply) || board_.halfmove_clock() >= 100)) return 0;
    if (ply > seldepth_) seldepth_ = ply;

    const bool in_check = board_.in_check();

    // Stand pat: even after the opponent's best capture we are allowed to do
    // nothing, so the static score is a lower bound - unless we are in check,
    // where "doing nothing" is not an option.
    int best = in_check ? mated_in(ply)
                        : adjust_eval_with_corr(board_.side_to_move(), evaluate(board_));
    const int stand_pat = best;
    const Color us = board_.side_to_move();
    const bool has_non_pawn = board_.has_non_pawn_material(us);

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

    const std::uint64_t their_king = board_.pieces(~us, PieceType::King);

    for (int i = 0; i < count; ++i) {
        pick_best(scored.data(), i, count);
        const Move m = scored[i].move;

        if ((square_bb(m.to()) & their_king) != 0) continue;

        if (!in_check && has_non_pawn && !is_mate_score(alpha)) {
            int gain = 0;
            if (m.is_en_passant()) {
                gain = ORDER_VALUE[static_cast<int>(PieceType::Pawn)];
            } else if (board_.piece_on(m.to()) != Piece::None) {
                gain = ORDER_VALUE[static_cast<int>(type_of(board_.piece_on(m.to())))];
            }
            if (m.is_promotion()) {
                gain += ORDER_VALUE[static_cast<int>(m.promotion_type())] -
                        ORDER_VALUE[static_cast<int>(PieceType::Pawn)];
            }

            constexpr int DELTA_MARGIN = 200;
            if (stand_pat + gain + DELTA_MARGIN <= alpha) continue;
        }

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
    if (thread_id_ > 0) {
        limits_.movetime_ms = 0;
        limits_.soft_movetime_ms = 0;
        limits_.node_limit = 0;
        limits_.infinite = true;
        limits_.ponder = false;
    } else {
        for (auto& side_history : pawn_corr_hist_) {
            for (int& correction : side_history) correction = (correction * 3) / 4;
        }
    }
    pondering_.store(limits_.ponder, std::memory_order_release);
    if (!search_prepared_.exchange(false, std::memory_order_acq_rel)) {
        if (thread_id_ == 0) {
            start_time_ns_.store(clock_now_ns(), std::memory_order_relaxed);
        }
    }
    nodes_.store(0, std::memory_order_relaxed);
    stop_ = false;
    seldepth_ = 0;
    on_currmove_ = &on_currmove;
    root_depth_ = 0;

    std::fill(std::begin(pv_len_), std::end(pv_len_), 0);
    std::fill(std::begin(move_stack_), std::end(move_stack_), Move::none());
    std::fill(std::begin(ply_piece_), std::end(ply_piece_), Piece::None);
    std::fill(std::begin(ply_to_), std::end(ply_to_), Square::None);
    for (auto& killer_pair : killers_) {
        killer_pair[0] = Move::none();
        killer_pair[1] = Move::none();
    }
    std::fill(&countermoves_[0][0], &countermoves_[0][0] + SQUARE_NB * SQUARE_NB, Move::none());
    for (auto& row : history_) {
        for (int& slot : row) slot /= 2;
    }

    if (thread_id_ == 0) tt_.new_search();

    key_stack_.clear();
    key_stack_.insert(key_stack_.end(), game_keys_.begin(), game_keys_.end());
    key_stack_.push_back(board_.key());

    SearchResult result;
    const auto wait_for_ponder = [this]() {
        while (pondering_.load(std::memory_order_acquire)) {
            if (external_stop_ != nullptr &&
                external_stop_->load(std::memory_order_acquire)) {
                stop_ = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };

    // Establish that there is something to search, and have a legal fallback
    // move in case the very first iteration runs out of time.
    MoveList root_moves;
    generate_legal(board_, root_moves);
    if (root_moves.empty()) {
        wait_for_ponder();
        result.score = board_.in_check() ? mated_in(0) : 0;
        result.seconds = elapsed_seconds();
        result.aborted = stop_;
        return result;
    }
    result.best = root_moves[0];

    const int max_depth = limits_.depth > 0 && !limits_.infinite
                              ? std::min(limits_.depth, MAX_PLY - 2)
                              : MAX_PLY - 2;

    int prev_score = 0;

    for (int depth = 1; depth <= max_depth; ++depth) {
        if (thread_id_ > 0 && depth > 1 && ((depth + thread_id_) % 2 == 0)) continue;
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
        result.nodes = nodes();
        result.seconds = elapsed_seconds();
        result.hashfull = tt_.hashfull();
        result.aborted = false;

        if (pv_len_[0] > 0) {
            result.best = pv_[0][0];
            result.pv.assign(pv_[0], pv_[0] + pv_len_[0]);
        }

        prev_score = score;

        if (thread_id_ == 0 && on_iteration) on_iteration(result);

        // A mate is proven; going deeper can only find a shorter one, and this
        // test catches that too.  `go infinite` keeps going until stopped, as
        // the protocol asks.
        if (!pondering_.load(std::memory_order_acquire) && !limits_.infinite &&
            is_mate_score(score) &&
            SCORE_MATE - std::abs(score) <= depth) {
            break;
        }

        // Do not start another iteration once the soft budget has elapsed.
        // The hard limit above remains the safety cap for an active iteration.
        if (!pondering_.load(std::memory_order_acquire) && limits_.soft_movetime_ms > 0) {
            const auto elapsed_ns =
                clock_now_ns() - start_time_ns_.load(std::memory_order_acquire);
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::nanoseconds(elapsed_ns))
                                .count();
            if (ms >= limits_.soft_movetime_ms) break;
        }
    }

    if (thread_id_ > 0 && !stop_ && external_stop_ != nullptr) {
        while (!external_stop_->load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        stop_ = true;
    } else if (thread_id_ == 0 && pondering_.load(std::memory_order_acquire) && !stop_) {
        wait_for_ponder();
    }

    on_currmove_ = nullptr;
    result.nodes = nodes();
    result.seconds = elapsed_seconds();
    result.hashfull = tt_.hashfull();
    result.aborted = stop_;

    return result;
}

}  // namespace uc
