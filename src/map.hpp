// Phase 3: seed-generated wall maps ("maze" mode), Pac-Man style.
//
// The map is built in the top-left quadrant and mirrored left/right and
// top/bottom, so no spawn corner is favoured. Wall pieces (bars, L, T and
// blocks) never touch each other, which leaves corridors at least one tile
// wide between them; the outer ring of the arena is always open. A final
// flood fill turns any pocket that cannot be reached into wall, so every open
// tile is reachable from every other.
//
// The generator draws only from its own seed stream (SS_MAP), so turning
// mazes on never changes the spawn, battery or robot random streams.
#pragma once
#include <cstdint>
#include <vector>

namespace gb {

// Cells: 1 = wall, 0 = open. Row-major, width * height.
// densityPercent is the target share of wall tiles (clamped to 0..35; pieces may
// not touch, so maps fill up at about 30%).
std::vector<char> generateMaze(int width, int height, int densityPercent, uint64_t seed);

// True when every open tile can reach every other (4-way moves).
bool mazeConnected(const std::vector<char>& walls, int width, int height);

} // namespace gb
