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
#include <cstdint>
#include <functional>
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

    /// Keys of the positions *before* the root, oldest first.  Repetition
    /// detection needs the real game, not just the search tree.
    void set_game_history(const std::vector<std::uint64_t>& keys) { game_keys_ = keys; }
    void clear_game_history() { game_keys_.clear(); }

    /// An external "stop now" flag, typically owned by the UCI layer and set by
    /// the thread that reads stdin.  It is never cleared here: the owner resets
    /// it before launching the next search.
    void set_stop_flag(const std::atomic<bool>* flag) noexcept { external_stop_ = flag; }

    /// Called once per completed iteration, for progress reporting.
    using InfoCallback = std::function<void(const SearchResult&)>;

    /// Called when searching root moves after 1000 ms have elapsed.
    using CurrmoveCallback = std::function<void(int depth, Move move, int move_number)>;

    /// Searches the board's current position.  The board is restored exactly.
    SearchResult go(const SearchLimits& limits, const InfoCallback& on_iteration = {},
                    const CurrmoveCallback& on_currmove = {});

private:
    struct ScoredMove {
        Move move;
        int score;
    };

    int search(int depth, int alpha, int beta, int ply, bool pv_node, bool allow_null = true);
    int qsearch(int alpha, int beta, int ply);

    bool check_limits();
    int score_move(Move m, Move tt_move, int ply) const;
    void update_pv(int ply, Move m);
    bool in_repetition(int ply) const;
    double elapsed_seconds() const;

    Board& board_;
    TranspositionTable& tt_;

    std::vector<std::uint64_t> game_keys_;
    std::vector<std::uint64_t> key_stack_;

    SearchLimits limits_;
    std::chrono::steady_clock::time_point start_{};
    std::uint64_t nodes_ = 0;
    bool stop_ = false;
    const std::atomic<bool>* external_stop_ = nullptr;
    int seldepth_ = 0;

    Move killers_[MAX_PLY][2]{};
    Move countermoves_[SQUARE_NB][SQUARE_NB]{};
    Move move_stack_[MAX_PLY]{};
    int eval_stack_[MAX_PLY]{};
    int history_[SQUARE_NB][SQUARE_NB]{};

    const CurrmoveCallback* on_currmove_ = nullptr;
    int root_depth_ = 0;

    Move pv_[MAX_PLY][MAX_PLY]{};
    int pv_len_[MAX_PLY]{};
};

}  // namespace uc
