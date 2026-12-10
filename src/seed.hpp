// Seeds and random numbers.
//
// Every random decision is drawn from its own stream, derived from one seed.
// Adding a new consumer (for example the Phase 3 map generator, which already
// has SS_MAP reserved) never shifts the numbers any other stream produces, so a
// seed keeps meaning the same arena and the same evolution run forever.
#pragma once
#include <cstdint>

namespace gb {

enum SeedStream : uint64_t {
    SS_MAP = 1,      // reserved: Phase 3 wall generator
    SS_SPAWN = 2,    // robot start tiles and facings
    SS_BATTERY = 3,  // battery tiles
    SS_BOT = 4,      // per-robot rand() stream, index = robot slot
    SS_ROUND = 10,   // evolution: generation -> round seeds
    SS_MUTATE = 11,  // evolution: mutations for a generation
    SS_ORDER = 12,   // evolution: slot order shuffle for a round
    SS_BENCH = 13,   // evolution: fixed benchmark battles
    SS_OUTSIDER = 14, // evolution: outsider (gauntlet) battles of a generation
    SS_CONFIRM = 15,  // evolution: fresh battles that confirm a takeover
    SS_PRUNE = 16,    // evolution: battles that check a pruned script still behaves the same
    SS_NEUTRAL = 17,  // evolution: battles that check a child behaves differently from its parent
    SS_HOLDOUT = 18,  // evolution: fixed held-out battles (bots selection never sees)
    SS_HISTORY = 19,  // evolution: fixed battles against archived champions
    SS_PAST = 20,     // evolution: which archived champions fill gauntlet seats
    SS_PORTAL = 21,   // where portals send robots
};

inline uint64_t mix64(uint64_t z) {
    z += 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

inline uint64_t deriveSeed(uint64_t seed, uint64_t stream, uint64_t index = 0) {
    return mix64(mix64(seed ^ mix64(stream * 0xD1B54A32D192ED03ULL)) + index);
}

struct Rng {
    uint64_t s = 1;
    Rng() = default;
    explicit Rng(uint64_t seed) { reseed(seed); }
    void reseed(uint64_t seed) { s = mix64(seed); if (!s) s = 1; }
    uint64_t next() {
        s ^= s >> 12;
        s ^= s << 25;
        s ^= s >> 27;
        return s * 2685821657736338717ULL;
    }
    int below(int n) { return n <= 0 ? 0 : (int)(next() % (uint64_t)n); }
    int range(int lo, int hi) { return lo + below(hi - lo + 1); } // inclusive
    double unit() { return (double)(next() >> 11) * (1.0 / 9007199254740992.0); }
    bool chance(double p) { return unit() < p; }
};

} // namespace gb
