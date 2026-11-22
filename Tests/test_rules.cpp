// Rule and language tests. Exit code 0 means everything passed.
#include "arena.hpp"
#include "map.hpp"

#include <cstdio>
#include <memory>

using namespace gb;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

static Program P(const char* src) {
    Program p;
    CompileError e;
    if (!compile(src, p, e)) {
        std::printf("compile error in test script (line %d): %s\n", e.line, e.message.c_str());
        ++failures;
    }
    return p;
}

static bool compiles(const char* src) {
    Program p;
    CompileError e;
    return compile(src, p, e);
}

// Build an arena with two or more fixed robots.
struct Duel {
    std::vector<Program> progs;
    std::unique_ptr<Arena> arena;
    Duel(std::vector<const char*> scripts, Layout layout, Rules rules = Rules()) {
        for (auto s : scripts) progs.push_back(P(s));
        std::vector<const Program*> ptrs;
        for (auto& p : progs) ptrs.push_back(&p);
        arena.reset(new Arena(rules, ptrs, 1, &layout));
    }
    const Robot& r(int i) const { return arena->robots()[i]; }
};

int main() {
    // ---- language ----
    CHECK(compiles("move"));
    CHECK(compiles("scan ahead 1\nif seen == ENEMY then attack"));
    CHECK(compiles("scan forward 3; if seen == ENEMY then attack forward 1"));
    CHECK(compiles("scan at x + 2, y - 1\nif seen == BATTERY then\n  tx = 1\nelse\n  tx = 2\nend"));
    CHECK(compiles("if a == 1 then\n move\nelif a == 2 then\n turn left\nelse\n wait\nend"));
    CHECK(compiles("while 1\n  if ok then break\n  move\nend"));
    CHECK(compiles("mem[3] = mem[2] + rand(5)"));
    CHECK(!compiles("x = 5"));                 // x is a read-only sensor
    CHECK(!compiles("attack ahead 1 2"));      // junk after command
    CHECK(!compiles("if 1 then\n move"));      // missing end
    CHECK(!compiles("end"));                   // stray end
    CHECK(!compiles("break"));                 // break outside loop
    CHECK(!compiles("frobnicate"));            // unknown command
    CHECK(!compiles("a = (1 + 2"));            // unbalanced paren

    Rules base;

    // ---- a lone robot moves, pays upkeep ----
    {
        Layout L; L.robots = {{5, 5, 1}};
        Duel d({"move"}, L);
        d.arena->tick();
        CHECK(d.r(0).x == 6 && d.r(0).y == 5);
        CHECK(d.r(0).energy == 499);
        CHECK(d.r(0).ok == 1);
    }
    // ---- walls block movement but still cost the turn ----
    {
        Layout L; L.robots = {{39, 5, 1}};
        Duel d({"move"}, L);
        d.arena->tick();
        CHECK(d.r(0).x == 39);
        CHECK(d.r(0).ok == 0);
        CHECK(d.r(0).energy == 499);
    }
    // ---- turn takes one tick, then moves go that way ----
    {
        Layout L; L.robots = {{5, 5, 1}};
        Duel d({"turn south\nmove"}, L);
        d.arena->tick();
        CHECK(d.r(0).dir == 2 && d.r(0).x == 5 && d.r(0).y == 5);
        d.arena->tick();
        CHECK(d.r(0).y == 6);
    }
    // ---- attack hits an adjacent facing robot ----
    {
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 3}};
        Duel d({"attack", "wait"}, L);
        d.arena->tick();
        CHECK(d.r(1).energy == 500 - 100 - 1);
        CHECK(d.r(0).ok == 1);
        CHECK(d.r(0).damageDealt == 100);
    }
    // ---- defend makes the attack fail ----
    {
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 3}};
        Duel d({"attack", "defend"}, L);
        d.arena->tick();
        CHECK(d.r(1).energy == 499);
        CHECK(d.r(0).ok == 0);
    }
    // ---- attacker misses if the target moves away that same tick ----
    {
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 1}};
        Duel d({"attack", "move"}, L);
        d.arena->tick();
        CHECK(d.r(1).x == 7);
        CHECK(d.r(1).energy == 499);
        CHECK(d.r(0).ok == 0);
    }
    // ---- attacker hits a robot that moves INTO the targeted tile ----
    {
        Layout L; L.robots = {{5, 5, 1}, {7, 5, 3}};
        Duel d({"attack", "move"}, L);
        d.arena->tick();
        CHECK(d.r(1).x == 6);
        CHECK(d.r(1).energy == 500 - 100 - 1);
    }
    // ---- two robots moving into the same tile both bounce ----
    {
        Layout L; L.robots = {{5, 5, 1}, {7, 5, 3}};
        Duel d({"move", "move"}, L);
        d.arena->tick();
        CHECK(d.r(0).x == 5 && d.r(1).x == 7);
        CHECK(d.r(0).ok == 0 && d.r(1).ok == 0);
    }
    // ---- swapping places is blocked ----
    {
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 3}};
        Duel d({"move", "move"}, L);
        d.arena->tick();
        CHECK(d.r(0).x == 5 && d.r(1).x == 6);
    }
    // ---- following a moving robot works (train) ----
    {
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 1}};
        Duel d({"move", "move"}, L);
        d.arena->tick();
        CHECK(d.r(0).x == 6 && d.r(1).x == 7);
    }
    // ---- moving into a stationary robot is blocked ----
    {
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 1}};
        Duel d({"move", "wait"}, L);
        d.arena->tick();
        CHECK(d.r(0).x == 5);
    }
    // ---- refuel only works on a battery, consumes it ----
    {
        Rules r; r.startEnergy = 100;
        Layout L; L.robots = {{5, 5, 1}}; L.batteries = {{5, 5}};
        Duel d({"refuel\nrefuel"}, L, r);
        d.arena->tick();
        CHECK(d.r(0).energy == 499);
        CHECK(!d.arena->hasBattery(5, 5));
        d.arena->tick(); // nothing left to take
        CHECK(d.r(0).energy == 498);
        CHECK(d.r(0).ok == 0);
    }
    // ---- scan then attack across two ticks ----
    {
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 3}};
        Duel d({"scan ahead 1\nif seen == ENEMY then attack", "wait"}, L);
        d.arena->tick();
        CHECK(d.r(0).vm.sense[S_SEEN] == C_ENEMY);
        CHECK(d.r(1).energy == 499);
        d.arena->tick();
        CHECK(d.r(1).energy == 499 - 100 - 1);
    }
    // ---- scan by coordinates reports battery, wall and range limit ----
    {
        Layout L; L.robots = {{5, 5, 1}}; L.batteries = {{8, 7}};
        Duel d({"scan at 8, 7\nscan at 0 - 1, 5\nscan at 30, 5"}, L);
        d.arena->tick();
        CHECK(d.r(0).vm.sense[S_SEEN] == C_BATTERY);
        d.arena->tick();
        CHECK(d.r(0).vm.sense[S_SEEN] == C_WALL);
        d.arena->tick();
        CHECK(d.r(0).ok == 0); // beyond scan radius
    }
    // ---- victim learns who hit it ----
    {
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 0}};
        Duel d({"attack", "wait"}, L);
        d.arena->tick();
        CHECK(d.r(1).vm.sense[S_ATTACKED] == 1);
        CHECK(d.r(1).vm.sense[S_HIT_DIR] == 3); // attacker is to the west
    }
    // ---- kill credit and game end ----
    {
        Rules r; r.attackDamage = 600;
        Layout L; L.robots = {{5, 5, 1}, {6, 5, 3}};
        Duel d({"attack", "wait"}, L, r);
        d.arena->tick();
        CHECK(!d.r(1).alive);
        CHECK(d.r(0).kills == 1);
        CHECK(d.arena->over());
        auto rk = d.arena->ranks();
        CHECK(rk[0] == 1 && rk[1] == 2);
    }
    // ---- monitor: infinite loops do not hang and cost turns ----
    {
        Layout L; L.robots = {{5, 5, 1}};
        Duel d({"while 1\n  a = a + 1\nend"}, L);
        d.arena->tick();
        CHECK(d.r(0).strikes == 1);
        CHECK(d.r(0).act.kind == ActKind::Idle);
        CHECK(d.r(0).energy == 499);
    }
    // ---- everyone runs out of energy eventually ----
    {
        Layout L; L.robots = {{5, 5, 1}, {20, 20, 1}};
        Duel d({"wait", "wait"}, L);
        int guard = 0;
        while (!d.arena->over() && guard++ < 2000) d.arena->tick();
        CHECK(d.arena->over());
        CHECK(d.arena->tickCount() == 500);
    }
    // ---- determinism ----
    {
        Program a = P("scan ahead 1\nif seen == WALL then turn right\nif rand(3) == 0 then turn left\nmove");
        std::vector<const Program*> ptrs = {&a, &a, &a, &a};
        long long h[2] = {0, 0};
        for (int k = 0; k < 2; ++k) {
            Arena ar(Rules(), ptrs, 42);
            while (!ar.over()) ar.tick();
            for (auto& r : ar.robots()) h[k] = h[k] * 131 + r.x * 7 + r.y * 3 + r.deathTick;
            h[k] = h[k] * 131 + ar.tickCount();
        }
        CHECK(h[0] == h[1]);
    }

    // ================================================================ Phase 3: walls
    // ---- a wall tile blocks a move ----
    {
        Layout L; L.robots = {{5, 5, 1}}; L.walls = {{6, 5}};
        Duel d({"move"}, L);
        d.arena->tick();
        CHECK(d.r(0).x == 5 && d.r(0).ok == 0 && d.r(0).energy == 499);
    }
    // ---- scan ahead reports the first wall in the way, not what is behind it ----
    {
        Layout L; L.robots = {{5, 5, 1}, {9, 5, 3}}; L.walls = {{7, 5}};
        Duel d({"scan ahead 4\nmem[0] = seen\nscan ahead 1\nmem[1] = seen\nwait", "wait"}, L);
        d.arena->tick();
        CHECK(d.r(0).vm.sense[S_SEEN] == C_WALL);
        CHECK(d.r(0).tx == 7 && d.r(0).ty == 5); // display marks the wall it saw
        d.arena->tick();
        CHECK(d.r(0).vm.sense[S_SEEN] == C_EMPTY);
    }
    // ---- scan ahead straight at a wall tile ----
    {
        Layout L; L.robots = {{5, 5, 1}}; L.walls = {{6, 5}};
        Duel d({"scan ahead 1"}, L);
        d.arena->tick();
        CHECK(d.r(0).vm.sense[S_SEEN] == C_WALL);
    }
    // ---- scan at: line of sight is blocked by walls, clear otherwise ----
    {
        Layout L; L.robots = {{5, 5, 1}, {9, 5, 3}}; L.walls = {{7, 5}};
        Duel d({"scan at 9, 5", "wait"}, L);
        d.arena->tick();
        CHECK(d.r(0).vm.sense[S_SEEN] == C_WALL);
        Layout L2; L2.robots = {{5, 5, 1}, {9, 5, 3}}; L2.walls = {{7, 8}};
        Duel d2({"scan at 9, 5", "wait"}, L2);
        d2.arena->tick();
        CHECK(d2.r(0).vm.sense[S_SEEN] == C_ENEMY);
        // a diagonal look that squeezes between two walls touching at a corner is blocked
        Layout L3; L3.robots = {{5, 5, 1}, {7, 7, 3}}; L3.walls = {{6, 5}, {5, 6}};
        Duel d3({"scan at 7, 7", "wait"}, L3);
        d3.arena->tick();
        CHECK(d3.r(0).vm.sense[S_SEEN] == C_WALL);
    }
    // ---- attacks do not pass through walls (with a longer attack range) ----
    {
        Rules rr; rr.attackRange = 3;
        Layout L; L.robots = {{5, 5, 1}, {7, 5, 3}}; L.walls = {{6, 5}};
        Duel d({"attack ahead 2", "wait"}, L, rr);
        d.arena->tick();
        CHECK(d.r(0).ok == 0 && d.r(1).energy == 499);
        Layout L2; L2.robots = {{5, 5, 1}, {7, 5, 3}};
        Duel d2({"attack ahead 2", "wait"}, L2, rr);
        d2.arena->tick();
        CHECK(d2.r(0).ok == 1 && d2.r(1).energy == 399);
    }
    // ---- generated mazes: symmetric, connected, reproducible, nothing spawns inside a wall ----
    {
        for (uint64_t seed = 1; seed <= 40; ++seed) {
            auto m = generateMaze(40, 40, 25, seed);
            int walls = 0;
            bool sym = true;
            for (int y = 0; y < 40; ++y)
                for (int x = 0; x < 40; ++x) {
                    walls += m[y * 40 + x];
                    sym = sym && m[y * 40 + x] == m[y * 40 + 39 - x] && m[y * 40 + x] == m[(39 - y) * 40 + x];
                    if (x == 0 || y == 0 || x == 39 || y == 39) CHECK(!m[y * 40 + x]); // outer ring open
                }
            CHECK(sym);
            CHECK(mazeConnected(m, 40, 40));
            CHECK(walls > 300 && walls < 560);
            CHECK(m == generateMaze(40, 40, 25, seed));
        }
        CHECK(generateMaze(40, 40, 25, 1) != generateMaze(40, 40, 25, 2));
        auto none = generateMaze(40, 40, 0, 9);
        int n = 0;
        for (char c : none) n += c;
        CHECK(n == 0);

        Program w = P("scan ahead 1\nif seen == WALL then turn right\nif rand(4) == 0 then turn left\nmove");
        std::vector<const Program*> ptrs = {&w, &w, &w, &w};
        Rules maze; maze.map = MAP_MAZE;
        for (uint64_t seed = 1; seed <= 30; ++seed) {
            Arena a(maze, ptrs, seed);
            CHECK(a.hasWalls());
            for (auto& r : a.robots()) CHECK(!a.isWall(r.x, r.y));
            for (auto& b : a.batteryList()) CHECK(!a.isWall(b.first, b.second));
            CHECK((int)a.batteryList().size() == maze.batteries);
            while (!a.over()) {
                a.tick();
                for (auto& r : a.robots()) CHECK(!a.isWall(r.x, r.y)); // nobody ever walks into a wall
            }
        }
        // the maze comes from the battle seed, or from map_seed when one is set
        Arena a1(maze, ptrs, 5), a2(maze, ptrs, 6);
        CHECK(a1.wallGrid() != a2.wallGrid());
        maze.mapSeed = 77;
        Arena b1(maze, ptrs, 5), b2(maze, ptrs, 6);
        CHECK(b1.wallGrid() == b2.wallGrid());
        CHECK(b1.wallGrid() == generateMaze(40, 40, maze.wallDensity, deriveSeed(77, SS_MAP)));
        // an open arena has no walls at all
        Arena o(Rules(), ptrs, 5);
        CHECK(!o.hasWalls() && o.wallList().empty());
    }

    if (failures == 0) std::puts("all tests passed");
    else std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
