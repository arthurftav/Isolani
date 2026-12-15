#include "tt.hpp"

#include <algorithm>
#include <limits>

namespace uc {
namespace {

constexpr std::size_t BYTES_PER_MEGABYTE = 1024 * 1024;

/// Largest power of two that is <= value (and at least 1).
std::size_t floor_power_of_two(std::size_t value) noexcept {
    std::size_t result = 1;
    while (result * 2 <= value) result *= 2;
    return result;
}

}  // namespace

TranspositionTable::TranspositionTable(std::size_t megabytes) {
    resize(megabytes);
}

void TranspositionTable::resize(std::size_t megabytes) {
    const std::size_t clusters = std::max<std::size_t>(
        1, (megabytes * BYTES_PER_MEGABYTE) / sizeof(Cluster));

    clusters_.assign(floor_power_of_two(clusters), Cluster{});
    mask_ = clusters_.size() - 1;
    generation_ = 0;
}

void TranspositionTable::clear() {
    std::fill(clusters_.begin(), clusters_.end(), Cluster{});
    generation_ = 0;
}

void TranspositionTable::new_search() noexcept { ++generation_; }

TTProbe TranspositionTable::probe(std::uint64_t key) const noexcept {
    TTProbe result;

    if (clusters_.empty()) return result;

    for (const TTEntry& entry : clusters_[key & mask_].entries) {
        if (entry.flag != TTFlag::None && entry.key == key) {
            result.found = true;
            result.depth = entry.depth;
            result.value = entry.value;
            result.flag = entry.flag;
            result.move = Move::from_raw(entry.move);
            return result;
        }
    }

    return result;
}

TTEntry* TranspositionTable::find_slot(std::uint64_t key) noexcept {
    Cluster& cluster = clusters_[key & mask_];

    // Same position already present: overwrite in place.
    for (TTEntry& entry : cluster.entries) {
        if (entry.flag != TTFlag::None && entry.key == key) return &entry;
    }

    // Otherwise take the least valuable entry: empty slots first, then the
    // shallowest one.  Entries left over from older searches lose a large
    // amount of "depth", so they are evicted before anything from this search.
    // (The empty sentinel is far below any real depth - 512, so an empty slot
    // always wins; it is deliberately not INT_MIN to keep the arithmetic in
    // range.)
    constexpr int EMPTY_VALUE = -1'000'000;

    TTEntry* victim = &cluster.entries[0];
    int victim_value = std::numeric_limits<int>::max();

    for (TTEntry& entry : cluster.entries) {
        int value = entry.flag == TTFlag::None ? EMPTY_VALUE : static_cast<int>(entry.depth);
        if (entry.generation != generation_) value -= 512;

        if (value < victim_value) {
            victim_value = value;
            victim = &entry;
        }
    }

    return victim;
}

void TranspositionTable::store(std::uint64_t key, int depth, int value, TTFlag flag,
                               Move move) noexcept {
    if (clusters_.empty()) return;

    TTEntry* slot = find_slot(key);

    // Never throw away a deeper result for the same position, or overwrite a
    // significantly deeper entry from the current search generation.
    if (slot->flag != TTFlag::None) {
        if (slot->key == key && slot->depth > depth) return;
        if (slot->generation == generation_ && slot->depth >= depth + 2) return;
    }

    slot->key = key;
    slot->value = static_cast<std::int16_t>(std::clamp(value, -32000, 32000));
    slot->move = move.raw();
    slot->depth = static_cast<std::int8_t>(std::clamp(depth, -1, 127));
    slot->flag = flag;
    slot->generation = generation_;
}

int TranspositionTable::hashfull() const noexcept {
    if (clusters_.empty()) return 0;

    const std::size_t sample = std::min<std::size_t>(clusters_.size(), 1000);
    std::size_t used = 0;

    for (std::size_t i = 0; i < sample; ++i) {
        for (const TTEntry& entry : clusters_[i].entries) {
            if (entry.flag != TTFlag::None) ++used;
        }
    }

    return static_cast<int>((used * 1000) / (sample * BUCKET_SIZE));
}

}  // namespace uc
