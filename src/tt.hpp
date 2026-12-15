#pragma once

// ---------------------------------------------------------------------------
// Ultrachess - transposition table.
//
// A fixed-size, always-replace-by-bucket table of 16-byte entries stored in
// 64-byte clusters, so a probe touches exactly one cache line.
//
// Each entry keeps the full 64-bit key (collisions are therefore detected
// exactly, never guessed), the search depth it was produced at, the score with
// a bound flag, the best move and a generation stamp.  The generation is bumped
// once per search, which lets replacement prefer entries from older searches
// over fresh ones even when they are deeper.
// ---------------------------------------------------------------------------

#include "types.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace uc {

/// What the stored score tells us about the true score.
enum class TTFlag : std::uint8_t {
    None = 0,   ///< empty entry
    Exact = 1,  ///< the search returned the exact score
    Lower = 2,  ///< fail-high: the true score is at least `value`
    Upper = 3,  ///< fail-low: the true score is at most `value`
};

struct TTEntry {
    std::uint64_t key = 0;                 ///< full Zobrist key, 0 never matches
    std::int16_t value = 0;                ///< score, already ply-adjusted
    std::uint16_t move = 0;                ///< raw Move (0 = no move)
    std::int8_t depth = -1;                ///< depth searched, -1 = empty
    TTFlag flag = TTFlag::None;
    std::uint16_t generation = 0;
};

static_assert(sizeof(TTEntry) == 16, "TTEntry must stay at 16 bytes");

/// The result of a probe.  `found` is false when the key is not in the table.
struct TTProbe {
    bool found = false;
    int depth = -1;
    int value = 0;
    TTFlag flag = TTFlag::None;
    Move move = Move::none();
};

inline constexpr std::size_t DEFAULT_HASH_MB = 128;

class TranspositionTable {
public:
    /// Rounds the size down to a whole number of clusters.
    explicit TranspositionTable(std::size_t megabytes = DEFAULT_HASH_MB);

    /// Re-allocates, clearing the table.
    void resize(std::size_t megabytes);

    void clear();

    /// Marks the start of a new search: older entries become more attractive to
    /// replace.
    void new_search() noexcept;

    /// Looks up `key`.  `found` is false when the position is unknown.
    TTProbe probe(std::uint64_t key) const noexcept;

    /// Stores the result of searching `key` to `depth`.  `value` must already be
    /// ply-adjusted (see the search's value_to_tt()).
    void store(std::uint64_t key, int depth, int value, TTFlag flag, Move move) noexcept;

    /// Permille of the table that is in use (0-1000), sampled from the first
    /// 1000 clusters.  Used for the eventual `info hashfull` line.
    int hashfull() const noexcept;

    std::size_t cluster_count() const noexcept { return clusters_.size(); }
    std::size_t megabytes() const noexcept {
        return (clusters_.size() * sizeof(Cluster)) / (1024 * 1024);
    }

private:
    static constexpr int BUCKET_SIZE = 4;

    struct Cluster {
        TTEntry entries[BUCKET_SIZE];
    };

    static_assert(sizeof(Cluster) == 64, "a cluster should be one cache line");

    TTEntry* find_slot(std::uint64_t key) noexcept;

    std::vector<Cluster> clusters_;
    std::size_t mask_ = 0;  ///< clusters_.size() - 1
    std::uint16_t generation_ = 0;
};

}  // namespace uc
