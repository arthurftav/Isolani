#include "timeman.hpp"

#include <algorithm>
#include <limits>

namespace uc {

TimeBudget allocate_time(const TimeControl& control, Color side_to_move,
                         std::int64_t overhead_ms) noexcept {
    // "Search until stop" and "think for exactly this long" are the two easy
    // cases; neither needs a clock.
    if (control.infinite) return {};

    if (control.movetime > 0) {
        const std::int64_t budget =
            std::max<std::int64_t>(1, control.movetime - std::max<std::int64_t>(0, overhead_ms));
        return {budget, budget};
    }

    const std::int64_t remaining =
        side_to_move == Color::White ? control.wtime : control.btime;
    const std::int64_t increment =
        side_to_move == Color::White ? control.winc : control.binc;

    // No clock at all: this is a `go depth`/`go nodes` search without a time
    // component, so do not invent a limit.
    if (remaining <= 0 && !control.has_clock()) return {};

    // The clock is already empty (or nearly): move now and hope the increment
    // refills it next move.
    if (remaining <= 0) return {1, 1};

    const std::int64_t nonnegative_overhead =
        std::max<std::int64_t>(0, overhead_ms);
    const std::int64_t usable =
        std::max<std::int64_t>(1, remaining - nonnegative_overhead);

    if (control.movestogo == 1) {
        const std::int64_t doubled_overhead =
            nonnegative_overhead > std::numeric_limits<std::int64_t>::max() / 2
                ? std::numeric_limits<std::int64_t>::max()
                : nonnegative_overhead * 2;
        const std::int64_t reserve = std::max<std::int64_t>(doubled_overhead, 150);
        const std::int64_t safe =
            std::max<std::int64_t>(1, remaining - std::min(remaining, reserve));
        const std::int64_t soft = std::max<std::int64_t>(1, safe - safe / 4);
        const std::int64_t ninety_percent =
            safe - safe / 10 - (safe % 10 == 0 ? 0 : 1);
        const std::int64_t hard = std::clamp(ninety_percent, soft, safe);
        return {soft, hard};
    }

    if (control.movestogo > 1) {
        const double horizon = static_cast<double>(control.movestogo) + 1.0;
        const double increment_bonus =
            0.75 * static_cast<double>(std::max<std::int64_t>(0, increment));
        const double requested_soft =
            static_cast<double>(usable) / horizon + increment_bonus;
        const std::int64_t soft =
            requested_soft >= static_cast<double>(usable)
                ? usable
                : std::max<std::int64_t>(1, static_cast<std::int64_t>(requested_soft));
        const std::int64_t doubled_soft =
            soft > std::numeric_limits<std::int64_t>::max() / 2
                ? std::numeric_limits<std::int64_t>::max()
                : soft * 2;
        const std::int64_t hard =
            std::min(usable, std::max(doubled_soft, usable / control.movestogo));
        return {soft, hard};
    }

    // How many moves are left in this time control?  With `movestogo` we know;
    // otherwise estimate from the amount of time on the clock: a long game has
    // more moves to share, a short one needs bigger slices to survive.
    int moves;
    if (control.movestogo > 0) {
        moves = control.movestogo;
    } else if (usable > 180'000) {
        moves = 48;
    } else if (usable > 60'000) {
        moves = 40;
    } else if (usable <= 25'000) {
        moves = usable > 10'000 ? 32 : 28;
    } else if (usable > 10'000) {
        moves = 30;
    } else {
        moves = 20;
    }

    // Opening dampener & middlegame distribution: applies even when `movestogo`
    // is given (e.g. 40/600+1), so move 1 never burns 40+ seconds.
    int phase_pct = 100;
    if (moves > 1 && control.move_number > 0) {
        if (control.move_number <= 14) {
            phase_pct = 25 + control.move_number * 5;
        } else if (control.move_number <= 28) {
            phase_pct = 115;
        }
    }

    std::int64_t soft;
    if (moves == 1) {
        // Last move before the increment: take most of what is left.
        soft = usable * 4 / 5;
    } else {
        soft = (usable / moves + increment * 3 / 4) * phase_pct / 100;
        if (increment > 0 && phase_pct < 100) {
            soft = std::max(soft, std::min(usable / 2, increment / 2));
        }

        // Never spend more than 1/25 (4%) of the remaining clock on one move.
        soft = std::min(soft, usable / 25);

        if (control.move_number > 0 && control.move_number <= 8) {
            soft = std::min<std::int64_t>(soft, 2500);
        }
    }

    soft = std::clamp<std::int64_t>(soft, 1, usable);

    // The hard ceiling allows an unexpectedly expensive iteration to run longer
    // than planned, but stays strictly capped in the opening (<= 5.0 s).
    const bool opening = moves > 1 && control.move_number > 0 && control.move_number <= 8;
    const int hard_mult = opening ? 2 : 3;
    std::int64_t hard =
        usable <= 25'000
            ? std::min(usable / 4, soft * hard_mult)
            : std::min(usable * 3 / 4, soft * hard_mult);
    if (opening) hard = std::min<std::int64_t>(hard, 5000);
    hard = std::clamp<std::int64_t>(hard, soft, usable);

    return {soft, hard};
}

}  // namespace uc
