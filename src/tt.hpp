#pragma once

// ---------------------------------------------------------------------------
// Isolani - transposition table.
//
// A fixed-size, always-replace-by-bucket table of 16-byte entries stored in
// 64-byte clusters, so a probe touches exactly one cache line.
//
// Each entry atomically stores a packed payload and the XOR of that payload
// with the full 64-bit key, allowing concurrent probes to validate snapshots.
// The generation is bumped once per primary search to prefer current entries.
// ---------------------------------------------------------------------------

#include "types.hpp"

#include <atomic>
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
    std::atomic<std::uint64_t> key_xor_data{0};
    std::atomic<std::uint64_t> data{0};

    TTEntry() noexcept = default;
    TTEntry(const TTEntry& other) noexcept
        : key_xor_data(other.key_xor_data.load(std::memory_order_relaxed)),
          data(other.data.load(std::memory_order_relaxed)) {}
    TTEntry& operator=(const TTEntry& other) noexcept {
        key_xor_data.store(other.key_xor_data.load(std::memory_order_relaxed),
                           std::memory_order_relaxed);
        data.store(other.data.load(std::memory_order_relaxed), std::memory_order_relaxed);
        return *this;
    }
    TTEntry(TTEntry&& other) noexcept : TTEntry(other) {}
    TTEntry& operator=(TTEntry&& other) noexcept { return *this = other; }

    void reset() noexcept {
        key_xor_data.store(0, std::memory_order_relaxed);
        data.store(0, std::memory_order_relaxed);
    }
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
    std::atomic<std::uint16_t> generation_{0};
};

}  // namespace uc
