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

// Scan results. MINE and TURRET are also the build types ("build mine", "build turret").
// A scan never reports MINE (mines are hidden); seen becomes MINE when a robot steps on one.
// DECOY, CHARGER, TRIPWIRE and SMOKE are build types too. A scan reads a decoy as ENEMY, a
// charger as CHARGER and smoke in the way as SMOKE; tripwires, like mines, are never seen.
enum Cell { C_EMPTY = 0, C_WALL = 1, C_BATTERY = 2, C_ENEMY = 3, C_MINE = 4, C_TURRET = 5,
            C_DECOY = 6, C_CHARGER = 7, C_TRIPWIRE = 8, C_SMOKE = 9, C_PORTAL = 10,
            C_SHOCKWAVE = 11, C_SNARE = 12, C_BOMB = 13, C_HARVESTER = 14, C_SHIELD = 15 };

struct Rules {
    int width = 40, height = 40;
    int startEnergy = 500, maxEnergy = 500;
    int batteries = 20;
    int attackDamage = 100;  // energy removed from a target hit by an attack
    int attackRange = 1;     // max distance for "attack ahead N"
    int scanRange = 10;      // max distance for "scan ahead N" and Chebyshev radius for "scan at"
    int vmBudget = 300;      // monitor: script instructions allowed per tick
    int maxTicks = 20000;    // hard stop (never reached in practice, energy runs out first)
    // Phase 3 maps. Open arenas play exactly as before; mazes add seed-generated walls.
    int map = 0;             // 0 = open, 1 = maze
    int wallDensity = 25;    // maze: target percent of wall tiles (fills up near 30)
    uint64_t mapSeed = 0;    // maze: 0 = a new maze every battle (from the battle seed), else this maze always
    // Building. "build wall|mine|turret" puts one on the tile ahead. Attacks wear built walls
    // down; maze walls never break. With buildCost 0 building is off and every build fails.
    int buildCost = 0;       // energy spent per wall, mine or turret built
    int buildMax = 8;        // walls one robot may have standing at once
    int wallHits = 3;        // landed attacks that break a built wall
    int mineMax = 8;         // mines one robot may have laid at once (one turret at a time is fixed)
    int decoyMax = 2;        // decoy clones one robot may have at once
    int decoyEnergy = 150;   // energy a decoy clone starts with (it can never refuel)
    int chargerTotal = 2;    // chargers one robot may build per battle (one standing at a time)
    int chargeAmount = 80;   // energy a charger holds
    int chargeRate = 4;      // energy a charger gives per tick to each robot in range
    int chargeRange = 2;     // a charger feeds robots up to this many tiles away (a square, like scan at)
    int tripMax = 4;         // tripwires per robot (they never go away)
    int smokeMax = 2;        // smoke clouds one robot may have at once
    int smokeTicks = 40;     // ticks a smoke cloud lasts
    int portalMax = 4;       // portals one robot may use per battle (each sends it to a random free tile)
    int portalRange = 2;     // 0 = land anywhere; N = land within N tiles (a square) of a random living enemy
    int shockwaveMax = 8;    // shockwaves one robot may use per battle (AoE attack within shockwaveRange)
    int shockwaveRange = 2;  // Chebyshev radius of a shockwave (default 2 = 5x5 square)
    int snareMax = 4;        // hidden snares one robot may have standing at once
    int snareTicks = 3;      // ticks a snared robot cannot move or portal
    int bombMax = 2;         // timed bombs one robot may have armed at once
    int bombFuse = 3;        // ticks until an armed bomb detonates
    int bombRange = 1;       // Chebyshev blast radius of a bomb (default 1 = 3x3 square)
    int harvesterTotal = 1;  // harvesters one robot may build per battle (one standing; destroyed after startEnergy given)
    int harvesterRate = 4;   // energy a harvester feeds its owner per tick
    int shieldTicks = 10;    // ticks a shield lasts before expiring (also breaks after absorbing 1 hit)
    int buildAllowed = 0x1fff; // build types allowed in battles, one bit per type (wall = bit 0 ... shield = bit 12)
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
    int id = 0;        // index in the arena's robot list (clones come after the players)
    int owner = -1;    // a decoy clone: the player that built it; -1 for a player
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
    int wallsBuilt = 0;  // walls this robot built
    int wallsUp = 0;     // of those, still standing
    int wallsBroken = 0; // built walls this robot helped break
    int minesLaid = 0;   // mines this robot laid
    int minesUp = 0;     // of those, still waiting
    int mineHits = 0;    // its mines that went off and did damage
    int turretsBuilt = 0;
    int turretUp = 0;    // 1 while its turret stands
    int turretHits = 0;  // its turret's shots that did damage
    int decoysBuilt = 0, decoysUp = 0, decoysStruck = 0; // struck: its clones destroyed by enemies
    int chargersBuilt = 0, chargerUp = 0;
    int charged = 0;     // energy this robot took from any charger
    int tripsBuilt = 0;
    int alerts = 0;      // times one of its tripwires was crossed by an enemy
    int smokesBuilt = 0, smokesUp = 0;
    int portals = 0;     // portals used (teleports)
    int shockwaves = 0, shockwaveHits = 0;
    int snaresLaid = 0, snaresUp = 0, snareHits = 0;
    int snared = 0;      // ticks remaining rooted by an enemy snare (blocks move and portal)
    int bombsLaid = 0, bombsUp = 0, bombHits = 0;
    int harvestersBuilt = 0, harvesterUp = 0, harvested = 0;
    int shieldsBuilt = 0, shieldTicks = 0, shieldBlocks = 0;
};

struct Turret { int x, y, owner, placed; }; // placed = tick it was built; it fires from the next tick
struct Charger { int x, y, owner, left; };  // left: energy it still holds
struct Cloud { int owner, placed, n; int x[3], y[3]; }; // up to three smoke tiles
struct Bomb { int x, y, owner, placed; };   // detonates when tick - placed >= bombFuse
struct Harvester { int x, y, owner, left; }; // left: starts at startEnergy; destroyed at 0

// tx,ty: where the target stood. Use these to draw: a clone that died this tick has already left
// the robot list, so its index may name nobody (or, after the list closes up, another clone).
struct HitEvent { int attacker, target; bool landed; int tx = 0, ty = 0; };
struct TickEvents {
    std::vector<HitEvent> hits;
    std::vector<std::pair<int, int>> pickups; // batteries consumed this tick
    std::vector<int> deaths;
    std::vector<std::pair<int, int>> built;    // walls built this tick
    std::vector<std::pair<int, int>> wallHits; // built walls struck by attacks this tick (once per tile)
    std::vector<std::pair<int, int>> broken;   // built walls destroyed this tick
    struct Placed { int x, y, owner; };
    struct Blast { int x, y, victim; bool landed; };  // a mine going off (victim -1: nobody left)
    struct Shot { int x, y, target; bool landed; int tx = 0, ty = 0; }; // a turret at (x,y) firing at the robot at (tx,ty)
    std::vector<Placed> mines;                 // mines laid this tick
    std::vector<std::pair<int, int>> clicks;   // mines stepped on this tick (they go off next tick)
    std::vector<Blast> blasts;
    std::vector<Placed> turrets;               // turrets built this tick
    std::vector<Shot> shots;
    std::vector<std::pair<int, int>> turretsGone; // turrets that fired successfully or were destroyed
    std::vector<std::pair<int, int>> tripped;     // tripwires crossed by an enemy this tick
    std::vector<std::pair<int, int>> clonesGone;  // decoy clones that died or left with their builder
    struct Jump { int bot, fx, fy, tx, ty; };     // a portal: robot moved from (fx,fy) to (tx,ty)
    std::vector<Jump> portals;
    struct Shockwave { int bot, x, y, range; };   // a shockwave AoE attack centered at (x,y)
    std::vector<Shockwave> shockwaves;
    std::vector<std::pair<int, int>> snared;      // snares triggered by an enemy this tick
    struct BombBlast { int x, y, owner, range; }; // a bomb detonating at (x,y)
    std::vector<BombBlast> bombBlasts;
    // hits, shots and blasts can name a clone: look robots up with Arena::bot(), not robots()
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
    // The players only, in battle order. Decoy clones are robots too but never place or score;
    // see clones() and bot().
    struct Span {
        const Robot* p;
        size_t n;
        size_t size() const { return n; }
        bool empty() const { return n == 0; }
        const Robot& operator[](size_t i) const { return p[i]; }
        const Robot* begin() const { return p; }
        const Robot* end() const { return p + n; }
    };
    Span robots() const { return {robots_.data(), players_}; }
    Span clones() const { return {robots_.data() + players_, robots_.size() - players_}; }
    // Any robot by the index events use (players first, then clones).
    const Robot& bot(int i) const { return robots_[(size_t)i]; }
    int players() const { return (int)players_; }
    std::vector<Robot>& robotsMutable() { return robots_; }
    const TickEvents& events() const { return ev_; }

    bool hasBattery(int x, int y) const { return inBounds(x, y) && bat_[y * rules_.width + x]; }
    bool isWall(int x, int y) const { return hasWalls_ && inBounds(x, y) && wall_[y * rules_.width + x]; }
    bool hasWalls() const { return hasWalls_; }
    const std::vector<char>& wallGrid() const { return wall_; } // row-major, empty when the map is open
    std::vector<std::pair<int, int>> wallList() const;
    // Hits a built wall can still take; 0 for maze walls and empty tiles.
    int wallHp(int x, int y) const { return hp_.empty() || !inBounds(x, y) ? 0 : hp_[y * rules_.width + x]; }
    std::vector<std::pair<int, int>> batteryList() const;
    int batteryCount() const { return batCount_; }
    bool hasTripwires() const { return !trip_.empty(); }
    // Owner of the mine on a tile, or -1. Mines are hidden from scripts, not from viewers.
    int mineAt(int x, int y) const { return mine_.empty() || !inBounds(x, y) ? -1 : mine_[y * rules_.width + x]; }
    const std::vector<Turret>& turrets() const { return turrets_; }
    const std::vector<Charger>& chargers() const { return chargers_; }
    const std::vector<Cloud>& clouds() const { return clouds_; }
    // Owner of the tripwire on a tile, or -1 (hidden from scripts, not from viewers).
    int tripAt(int x, int y) const { return trip_.empty() || !inBounds(x, y) ? -1 : trip_[y * rules_.width + x]; }
    bool isSmoke(int x, int y) const { return !smokeCount_.empty() && inBounds(x, y) && smokeCount_[y * rules_.width + x] > 0; }
    bool hasSnares() const { return !snare_.empty(); }
    int snareAt(int x, int y) const { return snare_.empty() || !inBounds(x, y) ? -1 : snare_[y * rules_.width + x]; }
    const std::vector<Bomb>& bombs() const { return bombs_; }
    const std::vector<Harvester>& harvesters() const { return harvesters_; }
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
    // First wall or smoke tile on the straight line from (x0,y0) to (x1,y1), target included.
    bool traceSight(int x0, int y0, int x1, int y1, int& bx, int& by) const;

    Rules rules_;
    std::vector<Robot> robots_;   // players, then decoy clones
    size_t players_ = 0;
    uint64_t seed_ = 0;
    int clonesMade_ = 0;          // seeds each clone's rand() stream
    struct Pending { int x, y, dir, owner; };
    std::vector<Pending> pending_; // clones built this tick; they join at the end of it
    int side(int i) const { return robots_[i].owner >= 0 ? robots_[i].owner : i; } // player a robot plays for
    void spawnClones();
    std::vector<char> bat_;
    int batCount_ = 0;
    std::vector<char> wall_;
    bool hasWalls_ = false;
    std::vector<int> hp_, owner_; // built walls: hits left and builder; sized on the first build
    std::vector<int> mine_;       // mine owner per tile, -1 for none; sized on the first mine
    struct Click { int tile, victim, owner, tick; };
    std::vector<Click> clicks_;   // mines stepped on, going off on the tick after
    std::vector<Turret> turrets_;
    std::vector<char> heard_;     // per robot: stepped on a mine this tick (seen = MINE)
    std::vector<Charger> chargers_;
    std::vector<Cloud> clouds_;
    std::vector<uint8_t> smokeCount_; // per-tile active smoke cloud count; sized on the first smoke
    std::vector<int> trip_;       // tripwire owner per tile, -1 for none; sized on the first tripwire
    std::vector<int> alert_;      // per robot: tile of the first tripwire crossed this tick, or -1
    std::vector<int> snare_;      // snare owner per tile, -1 for none; sized on the first snare
    std::vector<char> snaredNow_; // per robot: stepped on a snare this tick (seen = SNARE)
    std::vector<Bomb> bombs_;
    std::vector<Harvester> harvesters_;
    struct BotPos { int16_t x, y; uint8_t alive; };
    std::vector<BotPos> pos_;     // compact mirror of robots_ positions/alive for fast robotAt()
    Rng portalRng_;               // destinations of portals (its own stream: never shifts other randomness)
    int turretAt(int x, int y) const;
    int chargerAt(int x, int y) const;
    int bombAt(int x, int y) const;
    int harvesterAt(int x, int y) const;
    bool tileFree(int x, int y) const; // nothing there to stop a build
    void resolveBuilds();
    void breakWalls();
    void stepOnMines();
    // per-tick scratch, sized once so tick() does not allocate
    std::vector<char> mover_, blocked_, turretGone_, chargerGone_, bombGone_, harvesterGone_;
    std::vector<int> mx_, my_, dmg_, lastAttacker_, hitDir_, remap_, shockwavers_;
    std::vector<std::pair<int, int>> struck_; // (attacker, tile) for attacks that hit a built wall
    TickEvents ev_;
    int tick_ = 0;
    bool over_ = false;
};

} // namespace gb
