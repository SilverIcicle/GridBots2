// The arena: world state and simultaneous turn resolution.
//
// Coordinates: (0,0) is the top-left tile, x grows east, y grows south.
// Directions: 0 = NORTH (y-1), 1 = EAST (x+1), 2 = SOUTH (y+1), 3 = WEST (x-1).
#pragma once
#include "seed.hpp"
#include "vm.hpp"

#include <string>
#include <utility>
#include <vector>

namespace gb {

enum Cell { C_EMPTY = 0, C_WALL = 1, C_BATTERY = 2, C_ENEMY = 3 };

struct Rules {
    int width = 40, height = 40;
    int startEnergy = 500, maxEnergy = 500;
    int batteries = 20;
    int attackDamage = 100;  // energy removed from a target hit by an attack
    int attackRange = 1;     // max distance for "attack ahead N"
    int scanRange = 10;      // max distance for "scan ahead N" and Chebyshev radius for "scan at"
    int vmBudget = 256;      // monitor: script instructions allowed per tick
    int maxTicks = 20000;    // hard stop (never reached in practice, energy runs out first)
    // Phase 3 maps. Open arenas play exactly as before; mazes add seed-generated walls.
    int map = 0;             // 0 = open, 1 = maze
    int wallDensity = 25;    // maze: target percent of wall tiles (fills up near 30)
    uint64_t mapSeed = 0;    // maze: 0 = a new maze every battle (from the battle seed), else this maze always
};

enum MapKind { MAP_OPEN = 0, MAP_MAZE = 1 };

// Optional fixed starting layout (used by tests and for reproducing setups).
struct Layout {
    struct R { int x, y, dir; };
    std::vector<R> robots;
    std::vector<std::pair<int, int>> batteries;
    std::vector<std::pair<int, int>> walls; // used instead of the rules' map when not empty (tests)
};

struct Robot {
    int id = 0;
    std::string name;
    const Program* prog = nullptr;
    Vm vm;
    int x = 0, y = 0, dir = 0, energy = 0;
    bool alive = true;
    bool defending = false;
    Action act;        // what it did this tick
    int ok = 0;        // did that action succeed
    int tx = -1, ty = -1; // tile targeted by a scan/attack this tick (for display)
    int kills = 0, deathTick = -1;
    int damageDealt = 0, damageTaken = 0;
    int strikes = 0;   // ticks lost to the monitor (script ran too long without acting)
    int refuels = 0;
};

struct HitEvent { int attacker, target; bool landed; };
struct TickEvents {
    std::vector<HitEvent> hits;
    std::vector<std::pair<int, int>> pickups; // batteries consumed this tick
    std::vector<int> deaths;
};

class Arena {
public:
    // The seed is split into independent streams (see seed.hpp): spawns,
    // batteries and each robot's rand() never affect one another.
    Arena(const Rules& rules, const std::vector<const Program*>& progs, uint64_t seed,
          const Layout* layout = nullptr);

    // Advances one tick. Returns true while the game is still going afterwards.
    bool tick();

    bool over() const { return over_; }
    int tickCount() const { return tick_; }
    const Rules& rules() const { return rules_; }
    const std::vector<Robot>& robots() const { return robots_; }
    std::vector<Robot>& robotsMutable() { return robots_; }
    const TickEvents& events() const { return ev_; }

    bool hasBattery(int x, int y) const { return inBounds(x, y) && bat_[y * rules_.width + x]; }
    bool isWall(int x, int y) const { return hasWalls_ && inBounds(x, y) && wall_[y * rules_.width + x]; }
    bool hasWalls() const { return hasWalls_; }
    const std::vector<char>& wallGrid() const { return wall_; } // row-major, empty when the map is open
    std::vector<std::pair<int, int>> wallList() const;
    std::vector<std::pair<int, int>> batteryList() const;
    int aliveCount() const;
    // 1-based placement per robot; robots that died on the same tick (or survive to the end) tie.
    std::vector<int> ranks() const;

    static constexpr int DX[4] = {0, 1, 0, -1};
    static constexpr int DY[4] = {-1, 0, 1, 0};

private:
    bool inBounds(int x, int y) const { return x >= 0 && y >= 0 && x < rules_.width && y < rules_.height; }
    int robotAt(int x, int y) const; // index of living robot at tile or -1
    void doScan(Robot& r, int x, int y);
    // First wall on the straight line from (x0,y0) to (x1,y1), the target included.
    // A diagonal step squeezing between two walls is blocked too.
    bool sightBlocked(int x0, int y0, int x1, int y1, int& bx, int& by) const;

    Rules rules_;
    std::vector<Robot> robots_;
    std::vector<char> bat_;
    std::vector<char> wall_;
    bool hasWalls_ = false;
    // per-tick scratch, sized once so tick() does not allocate
    std::vector<char> mover_, blocked_;
    std::vector<int> mx_, my_, dmg_, lastAttacker_, hitDir_;
    TickEvents ev_;
    int tick_ = 0;
    bool over_ = false;
};

} // namespace gb
