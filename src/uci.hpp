#pragma once

// ---------------------------------------------------------------------------
// Isolani - UCI protocol front end.
//
// The class owns the board, the transposition table and the search, and reads
// commands from an input stream (stdin by default).  Searches run on their own
// thread so that `stop` and `quit` take effect immediately while the main
// thread stays blocked on the next command line - which is exactly what a GUI
// expects.
//
// The I/O is injected so that tests can drive complete sessions through
// string streams without spawning a process.
// ---------------------------------------------------------------------------

#include "board.hpp"
#include "book.hpp"
#include "search.hpp"
#include "timeman.hpp"
#include "tt.hpp"

#include <atomic>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace uc {

class UCI {
public:
    static constexpr int MIN_THREADS = 1;
    static constexpr int MAX_THREADS = 64;

    UCI();
    explicit UCI(std::istream& in, std::ostream& out);
    ~UCI();

    UCI(const UCI&) = delete;
    UCI& operator=(const UCI&) = delete;

    /// Reads commands until EOF or `quit`.  Any running search is stopped and
    /// joined before returning.
    int run();

    /// Executes one command line.  Returns false when the session should end
    /// (`quit`).  `run()` is just this in a loop, and tests call it directly
    /// when they need to wait for a specific search.
    bool execute_line(std::string_view line);

    /// Blocks until the current search (if any) has finished and printed its
    /// `bestmove`.  Safe to call when idle.
    void wait();

    // --- introspection, used by tests and diagnostics ---------------------
    const Board& board() const noexcept { return board_; }
    const std::vector<std::uint64_t>& game_history() const noexcept { return history_; }
    std::size_t hash_mb() const noexcept { return hash_mb_; }
    int hashfull() const noexcept { return tt_.hashfull(); }
    int threads() const noexcept { return threads_; }
    bool searching() const noexcept { return searching_.load(std::memory_order_acquire); }

private:
    using Tokens = std::vector<std::string>;

    void cmd_uci();
    void cmd_setoption(const Tokens& tokens);
    void cmd_ucinewgame();
    void cmd_position(const Tokens& tokens);
    void cmd_go(const Tokens& tokens);
    void cmd_stop();

    /// Applies one UCI move to the board, recording its key.  False when the
    /// move is not legal here.
    bool apply_move(const std::string& text);

    /// Stops a running search (if any) and joins its thread.
    void stop_and_wait();

    void start_search(const SearchLimits& limits);

    /// Builds an `info ...` line for a completed iteration.
    std::string info_line(const SearchResult& result) const;
    std::string bestmove_line(const SearchResult& result) const;

    /// Writes one complete line and flushes, holding a mutex so that the search
    /// thread and the command loop never interleave inside a line.
    void print(std::string line);

    std::istream& in_;
    std::ostream& out_;
    std::mutex out_mutex_;

    Board board_;
    TranspositionTable tt_;
    std::unique_ptr<Search> search_;
    std::vector<std::unique_ptr<Search>> helper_searches_;
    std::vector<Board> helper_boards_;
    std::vector<std::thread> helper_threads_;
    std::size_t hash_mb_ = DEFAULT_HASH_MB;
    int threads_ = 1;
    bool own_book_ = false;
    bool ponder_ = false;
    OpeningBook opening_book_;

    std::vector<std::uint64_t> history_;
    std::thread thread_;
    std::atomic<bool> stop_flag_{false};
    std::atomic<bool> searching_{false};
};

}  // namespace uc
