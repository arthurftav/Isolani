#include "tt.hpp"

#include <algorithm>
#include <bit>
#include <limits>

namespace uc {
namespace {

constexpr std::size_t BYTES_PER_MEGABYTE = 1024 * 1024;

struct TTData {
    std::int16_t value;
    std::uint16_t move;
    std::int8_t depth;
    TTFlag flag;
    std::uint16_t generation;
};

static_assert(sizeof(TTData) == sizeof(std::uint64_t));

std::uint64_t pack_data(const TTData& payload) noexcept {
    return static_cast<std::uint64_t>(std::bit_cast<std::uint16_t>(payload.value)) |
           (static_cast<std::uint64_t>(payload.move) << 16) |
           (static_cast<std::uint64_t>(std::bit_cast<std::uint8_t>(payload.depth)) << 32) |
           (static_cast<std::uint64_t>(payload.flag) << 40) |
           (static_cast<std::uint64_t>(payload.generation) << 48);
}

TTData unpack_data(std::uint64_t data) noexcept {
    return {
        std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(data)),
        static_cast<std::uint16_t>(data >> 16),
        std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(data >> 32)),
        static_cast<TTFlag>(static_cast<std::uint8_t>(data >> 40)),
        static_cast<std::uint16_t>(data >> 48),
    };
}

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
    generation_.store(0, std::memory_order_relaxed);
}

void TranspositionTable::clear() {
    for (Cluster& cluster : clusters_) {
        for (TTEntry& entry : cluster.entries) entry.reset();
    }
    generation_.store(0, std::memory_order_relaxed);
}

void TranspositionTable::new_search() noexcept {
    generation_.fetch_add(1, std::memory_order_relaxed);
}

TTProbe TranspositionTable::probe(std::uint64_t key) const noexcept {
    TTProbe result;

    if (clusters_.empty()) return result;

    for (const TTEntry& entry : clusters_[key & mask_].entries) {
        const std::uint64_t raw_data = entry.data.load(std::memory_order_relaxed);
        const std::uint64_t raw_key =
            entry.key_xor_data.load(std::memory_order_relaxed) ^ raw_data;
        const TTData payload = unpack_data(raw_data);
        if (payload.flag != TTFlag::None && raw_key == key) {
            result.found = true;
            result.depth = payload.depth;
            result.value = payload.value;
            result.flag = payload.flag;
            result.move = Move::from_raw(payload.move);
            return result;
        }
    }

    return result;
}

TTEntry* TranspositionTable::find_slot(std::uint64_t key) noexcept {
    Cluster& cluster = clusters_[key & mask_];
    const std::uint16_t current_generation = generation_.load(std::memory_order_relaxed);

    // Same position already present: overwrite in place.
    for (TTEntry& entry : cluster.entries) {
        const std::uint64_t raw_data = entry.data.load(std::memory_order_relaxed);
        const std::uint64_t raw_key =
            entry.key_xor_data.load(std::memory_order_relaxed) ^ raw_data;
        const TTData payload = unpack_data(raw_data);
        if (payload.flag != TTFlag::None && raw_key == key) return &entry;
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
        const std::uint64_t raw_data = entry.data.load(std::memory_order_relaxed);
        const std::uint64_t raw_key =
            entry.key_xor_data.load(std::memory_order_relaxed) ^ raw_data;
        const TTData payload = unpack_data(raw_data);
        if (payload.flag != TTFlag::None && raw_key == key) return &entry;
        int value =
            payload.flag == TTFlag::None ? EMPTY_VALUE : static_cast<int>(payload.depth);
        if (payload.generation != current_generation) value -= 512;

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
    const std::uint64_t raw_data = slot->data.load(std::memory_order_relaxed);
    const std::uint64_t raw_key =
        slot->key_xor_data.load(std::memory_order_relaxed) ^ raw_data;
    const TTData payload = unpack_data(raw_data);
    const std::uint16_t current_generation = generation_.load(std::memory_order_relaxed);

    // Never throw away a deeper result for the same position, or overwrite a
    // significantly deeper entry from the current search generation.
    if (payload.flag != TTFlag::None) {
        if (raw_key == key && payload.depth > depth) return;
        if (payload.generation == current_generation && payload.depth >= depth + 2) return;
    }

    const std::uint64_t new_data =
        pack_data({static_cast<std::int16_t>(std::clamp(value, -32000, 32000)), move.raw(),
                   static_cast<std::int8_t>(std::clamp(depth, -1, 127)), flag,
                   current_generation});
    slot->data.store(new_data, std::memory_order_relaxed);
    slot->key_xor_data.store(key ^ new_data, std::memory_order_relaxed);
}

int TranspositionTable::hashfull() const noexcept {
    if (clusters_.empty()) return 0;

    const std::size_t sample = std::min<std::size_t>(clusters_.size(), 1000);
    std::size_t used = 0;

    for (std::size_t i = 0; i < sample; ++i) {
        for (const TTEntry& entry : clusters_[i].entries) {
            const TTData payload = unpack_data(entry.data.load(std::memory_order_relaxed));
            if (payload.flag != TTFlag::None) ++used;
        }
    }

    return static_cast<int>((used * 1000) / (sample * BUCKET_SIZE));
}

}  // namespace uc
