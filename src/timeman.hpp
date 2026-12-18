#pragma once

// ---------------------------------------------------------------------------
// Isolani - time management.
//
// The engine is told how much time is left on the clock and how much is added
// after every move, and has to decide how long to think *now*.  Spending all
// the remaining time on one move is obviously wrong; spending one fixed slice
// per move ignores the increment and the number of moves left.
//
// Two budgets come out of the calculation:
//
//   soft_ms  the search finishes the iteration it is running, reports it, and
//            does not start another one once this much time has elapsed.  This
//            is the number that decides how strong the move is.
//   hard_ms  an absolute ceiling: an iteration that is taking far longer than
//            planned is aborted mid-flight, keeping the previous iteration's
//            move.  It is a safety net, not the normal stopping point.
//
// Both are zero when there is no limit at all (infinite search or no clock).
// ---------------------------------------------------------------------------

#include "types.hpp"

#include <cstdint>

namespace uc {

/// The clocks as received from the GUI, in milliseconds. Positive `movestogo`
/// is the number of moves until the next time renewal; 0 means sudden death.
/// `movetime` is the exact per-move budget from `go movetime`; `infinite` means
/// "search until stop".
struct TimeControl {
    std::int64_t wtime = 0;
    std::int64_t btime = 0;
    std::int64_t winc = 0;
    std::int64_t binc = 0;
    int movestogo = 0;
    std::int64_t movetime = 0;
    int move_number = 0;  ///< 1-based fullmove number; 0 means unspecified
    bool infinite = false;

    bool has_clock() const noexcept { return wtime > 0 || btime > 0; }
};

struct TimeBudget {
    std::int64_t soft_ms = 0;
    std::int64_t hard_ms = 0;

    bool unlimited() const noexcept { return soft_ms == 0 && hard_ms == 0; }
};

/// Time we assume is lost to the GUI, the operating system and the move itself.
/// Subtracted from every clock reading so that the engine does not flag itself.
inline constexpr std::int64_t DEFAULT_MOVE_OVERHEAD_MS = 80;

/// Decide how long `side_to_move` may think.  Pure function of the control, so
/// it can be unit tested without a search or a clock.
TimeBudget allocate_time(const TimeControl& control, Color side_to_move,
                         std::int64_t overhead_ms = DEFAULT_MOVE_OVERHEAD_MS) noexcept;

}  // namespace uc
