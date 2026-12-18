#pragma once

// ---------------------------------------------------------------------------
// Isolani - search.
//
// Iterative deepening over a fail-soft negamax with alpha-beta pruning, a
// transposition table, MVV-LVA/killer/history move ordering and a quiescence
// search that only looks at captures and promotions.
//
// Scores are centipawns.  Checkmate is encoded relative to the ply it is
// delivered at ("mate in 1" is SCORE_MATE - 1), so the search always prefers
// the fastest mate and the longest defence.
// ---------------------------------------------------------------------------

#include "board.hpp"
#include "tt.hpp"
#include "types.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace uc {

inline constexpr int SCORE_MATE = 32000;
inline constexpr int SCORE_INFINITE = 32001;

/// |score| above this means "forced mate" rather than a positional score.
inline constexpr int SCORE_MATE_THRESHOLD = SCORE_MATE - MAX_PLY;

constexpr bool is_mate_score(int score) noexcept {
    return score > SCORE_MATE_THRESHOLD || score < -SCORE_MATE_THRESHOLD;
}

/// Mate delivered in `ply` plies (1 = the side to move mates right now).
constexpr int mate_in(int ply) noexcept { return SCORE_MATE - ply; }
constexpr int mated_in(int ply) noexcept { return -SCORE_MATE + ply; }

struct SearchLimits {
    int depth = 0;                    ///< 0 = iterate until a limit below fires
    std::int64_t movetime_ms = 0;     ///< hard time cap, 0 = no cap
    std::int64_t soft_movetime_ms = 0;///< stop *starting* iterations at this, 0 = none
    std::uint64_t node_limit = 0;     ///< 0 = no node limit
    bool infinite = false;            ///< search until an external stop, even on mate
    bool ponder = false;              ///< keep searching until ponderhit or an external stop
};

struct SearchResult {
    Move best = Move::none();
    int score = 0;
    int depth = 0;
    int seldepth = 0;
    std::uint64_t nodes = 0;
    double seconds = 0.0;
    int hashfull = 0;   ///< permille of the transposition table in use
    bool aborted = false;
    std::vector<Move> pv;

    double nps() const noexcept {
        return seconds > 0.0 ? static_cast<double>(nodes) / seconds : 0.0;
    }
};

/// True when the position whose key is `keys.back()` already occurred earlier,
/// within the reversible window.  `keys` holds the key of every position from
/// the start of the game up to and including the current one.
bool is_repetition(const std::vector<std::uint64_t>& keys, int halfmove_clock) noexcept;

class Search {
public:
    Search(Board& board, TranspositionTable& tt) noexcept;

    void set_thread_id(int id) noexcept { thread_id_ = id; }
    int thread_id() const noexcept { return thread_id_; }
    std::uint64_t nodes() const noexcept { return nodes_.load(std::memory_order_relaxed); }

    /// Keys of the positions *before* the root, oldest first.  Repetition
    /// detection needs the real game, not just the search tree.
    void set_game_history(const std::vector<std::uint64_t>& keys) { game_keys_ = keys; }
    void clear_game_history() { game_keys_.clear(); }

    /// An external "stop now" flag, typically owned by the UCI layer and set by
    /// the thread that reads stdin.  It is never cleared here: the owner resets
    /// it before launching the next search.
    void set_stop_flag(const std::atomic<bool>* flag) noexcept { external_stop_ = flag; }

    /// Initializes timing and continuation-history state before a search.
    /// A full reset clears continuation history; otherwise it is decayed.
    void prepare_search(bool full_reset) noexcept;
    void ponderhit() noexcept;

    /// Called once per completed iteration, for progress reporting.
    using InfoCallback = std::function<void(const SearchResult&)>;

    /// Called when searching root moves after 1000 ms have elapsed.
    using CurrmoveCallback = std::function<void(int depth, Move move, int move_number)>;

    /// Searches the board's current position.  The board is restored exactly.
    SearchResult go(const SearchLimits& limits, const InfoCallback& on_iteration = {},
                    const CurrmoveCallback& on_currmove = {});

private:
    friend struct SearchTestAccess;

    struct ScoredMove {
        Move move;
        int score;
    };

    int search(int depth, int alpha, int beta, int ply, bool pv_node, bool allow_null = true,
               Move excluded_move = Move::none());
    int qsearch(int alpha, int beta, int ply);

    bool check_limits();
    int score_move(Move m, Move tt_move, int ply) const;
    int get_cont_history(int ply, Piece moved_piece, Square to) const noexcept;
    void update_cont_history(int ply, Piece moved_piece, Square to, int bonus) noexcept;
    int adjust_eval_with_corr(Color us, int raw_eval) const noexcept;
    void update_pawn_corr(Color us, int depth, int diff) noexcept;
    void update_pv(int ply, Move m);
    bool in_repetition(int ply) const;
    double elapsed_seconds() const;

    static constexpr std::size_t CORR_HIST_SIZE = 16384;
    static constexpr int CORR_HIST_GRAIN = 256;
    static constexpr int CORR_HIST_MAX = 16384;

    struct ContHistoryTable {
        int values[PIECE_NB][SQUARE_NB][PIECE_NB][SQUARE_NB]{};

        int (&at(int piece) noexcept)[SQUARE_NB][PIECE_NB][SQUARE_NB] {
            return values[piece];
        }

        const int (&at(int piece) const noexcept)[SQUARE_NB][PIECE_NB][SQUARE_NB] {
            return values[piece];
        }
    };

    Board& board_;
    TranspositionTable& tt_;

    std::vector<std::uint64_t> game_keys_;
    std::vector<std::uint64_t> key_stack_;

    SearchLimits limits_;
    std::atomic<std::int64_t> start_time_ns_{0};
    std::atomic<bool> pondering_{false};
    std::atomic<bool> search_prepared_{false};
    std::atomic<std::uint64_t> nodes_{0};
    bool stop_ = false;
    const std::atomic<bool>* external_stop_ = nullptr;
    int seldepth_ = 0;
    int thread_id_ = 0;

    Move killers_[MAX_PLY][2]{};
    Move countermoves_[SQUARE_NB][SQUARE_NB]{};
    Move move_stack_[MAX_PLY]{};
    int eval_stack_[MAX_PLY]{};
    int history_[SQUARE_NB][SQUARE_NB]{};
    Piece ply_piece_[MAX_PLY + 4]{};
    Square ply_to_[MAX_PLY + 4]{};
    std::unique_ptr<ContHistoryTable> cont_hist_;
    int pawn_corr_hist_[COLOR_NB][CORR_HIST_SIZE]{};

    const CurrmoveCallback* on_currmove_ = nullptr;
    int root_depth_ = 0;

    Move pv_[MAX_PLY][MAX_PLY]{};
    int pv_len_[MAX_PLY]{};
};

}  // namespace uc
