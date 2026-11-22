#include "arena.hpp"
#include "map.hpp"

#include <algorithm>
#include <climits>
#include <cstdlib>

namespace gb {

constexpr int Arena::DX[4];
constexpr int Arena::DY[4];

Arena::Arena(const Rules& rules, const std::vector<const Program*>& progs, uint64_t seed,
             const Layout* layout)
    : rules_(rules) {
    Rng spawnRng(deriveSeed(seed, SS_SPAWN));
    Rng batteryRng(deriveSeed(seed, SS_BATTERY));

    // Walls first. They come from their own stream, so an open arena (no walls)
    // draws exactly the same spawns and batteries as before mazes existed.
    if (layout && !layout->walls.empty()) {
        wall_.assign((size_t)rules_.width * rules_.height, 0);
        for (auto& w : layout->walls)
            if (inBounds(w.first, w.second)) { wall_[w.second * rules_.width + w.first] = 1; hasWalls_ = true; }
    } else if (rules_.map == MAP_MAZE) {
        const uint64_t ms = deriveSeed(rules_.mapSeed ? rules_.mapSeed : seed, SS_MAP);
        // Keep the last maze per thread: a fixed map_seed reuses one maze for every battle, and
        // the evolution gauntlet plays four battles on each seed back to back.
        thread_local struct { uint64_t key = 0; int w = 0, h = 0, d = -1; std::vector<char> m; } cache;
        if (cache.key == ms && cache.w == rules_.width && cache.h == rules_.height && cache.d == rules_.wallDensity &&
            !cache.m.empty()) {
            wall_ = cache.m;
        } else {
            wall_ = generateMaze(rules_.width, rules_.height, rules_.wallDensity, ms);
            cache.key = ms; cache.w = rules_.width; cache.h = rules_.height; cache.d = rules_.wallDensity;
            cache.m = wall_;
        }
        for (char c : wall_) hasWalls_ = hasWalls_ || c;
        if (!hasWalls_) wall_.clear();
    }

    bat_.assign((size_t)rules_.width * rules_.height, 0);
    const int n = (int)progs.size();
    robots_.resize(n);
    mover_.resize(n); blocked_.resize(n);
    mx_.resize(n); my_.resize(n); dmg_.resize(n); lastAttacker_.resize(n); hitDir_.resize(n);

    std::vector<char> used((size_t)rules_.width * rules_.height, 0);
    auto randomFreeTile = [&](Rng& rng, int& x, int& y) {
        do {
            x = rng.below(rules_.width);
            y = rng.below(rules_.height);
        } while (used[y * rules_.width + x] || (hasWalls_ && wall_[y * rules_.width + x]));
        used[y * rules_.width + x] = 1;
    };

    for (int i = 0; i < n; ++i) {
        Robot& r = robots_[i];
        r.id = i;
        r.prog = progs[i];
        if (layout && i < (int)layout->robots.size()) {
            r.x = layout->robots[i].x;
            r.y = layout->robots[i].y;
            r.dir = layout->robots[i].dir;
            used[r.y * rules_.width + r.x] = 1;
        } else {
            randomFreeTile(spawnRng, r.x, r.y);
            r.dir = spawnRng.below(4);
        }
        r.energy = rules_.startEnergy;
        r.vm.load(progs[i], deriveSeed(seed, SS_BOT, (uint64_t)i));
    }

    if (layout) {
        for (auto& b : layout->batteries)
            if (inBounds(b.first, b.second)) bat_[b.second * rules_.width + b.first] = 1;
    } else {
        for (int i = 0; i < rules_.batteries; ++i) {
            int x, y;
            randomFreeTile(batteryRng, x, y);
            bat_[y * rules_.width + x] = 1;
        }
    }
}

std::vector<std::pair<int, int>> Arena::batteryList() const {
    std::vector<std::pair<int, int>> out;
    for (int y = 0; y < rules_.height; ++y)
        for (int x = 0; x < rules_.width; ++x)
            if (bat_[y * rules_.width + x]) out.emplace_back(x, y);
    return out;
}

std::vector<std::pair<int, int>> Arena::wallList() const {
    std::vector<std::pair<int, int>> out;
    if (!hasWalls_) return out;
    for (int y = 0; y < rules_.height; ++y)
        for (int x = 0; x < rules_.width; ++x)
            if (wall_[y * rules_.width + x]) out.emplace_back(x, y);
    return out;
}

bool Arena::sightBlocked(int x0, int y0, int x1, int y1, int& bx, int& by) const {
    if (!hasWalls_) return false;
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, x = x0, y = y0;
    while (x != x1 || y != y1) {
        const int e2 = 2 * err;
        int nx = x, ny = y;
        if (e2 >= dy) { err += dy; nx += sx; }
        if (e2 <= dx) { err += dx; ny += sy; }
        if (nx != x && ny != y && isWall(nx, y) && isWall(x, ny)) { bx = nx; by = y; return true; }
        x = nx;
        y = ny;
        if (!inBounds(x, y)) return false; // leaving the arena reads as WALL anyway
        if (wall_[y * rules_.width + x]) { bx = x; by = y; return true; }
    }
    return false;
}

int Arena::aliveCount() const {
    int c = 0;
    for (auto& r : robots_) c += r.alive ? 1 : 0;
    return c;
}

int Arena::robotAt(int x, int y) const {
    for (size_t i = 0; i < robots_.size(); ++i)
        if (robots_[i].alive && robots_[i].x == x && robots_[i].y == y) return (int)i;
    return -1;
}

void Arena::doScan(Robot& r, int x, int y) {
    int code = C_EMPTY, dir = -1;
    if (!inBounds(x, y) || (hasWalls_ && wall_[y * rules_.width + x])) {
        code = C_WALL;
    } else {
        int o = robotAt(x, y);
        if (o >= 0 && o != r.id) { code = C_ENEMY; dir = robots_[o].dir; }
        else if (bat_[y * rules_.width + x]) code = C_BATTERY;
    }
    r.vm.sense[S_SEEN] = code;
    r.vm.sense[S_SEEN_DIR] = dir;
    r.tx = x;
    r.ty = y;
    r.ok = 1;
}

bool Arena::tick() {
    if (over_) return false;
    ++tick_;
    ev_.hits.clear(); // clear, not reassign: keeps capacity, so no allocation per tick
    ev_.pickups.clear();
    ev_.deaths.clear();
    const int n = (int)robots_.size();
    const int aliveAtStart = aliveCount();

    // ---- 1. Every living robot decides (scripts run; scans read the pre-move world) ----
    for (auto& r : robots_) {
        r.defending = false;
        r.ok = 0;
        r.tx = r.ty = -1;
        r.act = Action();
        if (!r.alive) continue;
        int32_t* s = r.vm.sense;
        s[S_X] = r.x; s[S_Y] = r.y; s[S_DIR] = r.dir; s[S_ENERGY] = r.energy;
        s[S_TICK] = tick_; s[S_ALIVE] = aliveAtStart;
        s[S_WIDTH] = rules_.width; s[S_HEIGHT] = rules_.height; s[S_MAXENERGY] = rules_.maxEnergy;

        bool tripped = false;
        r.act = r.vm.run(rules_.vmBudget, tripped);
        if (tripped) ++r.strikes;

        switch (r.act.kind) {
            case ActKind::ScanAhead: {
                int d = r.act.a;
                if (d < 1 || d > rules_.scanRange) {
                    s[S_SEEN] = C_EMPTY; s[S_SEEN_DIR] = -1; r.ok = 0;
                } else {
                    // Walls block the view: the scan reports the first wall in the way.
                    int tx = r.x + DX[r.dir] * d, ty = r.y + DY[r.dir] * d, bx, by;
                    if (sightBlocked(r.x, r.y, tx, ty, bx, by)) { tx = bx; ty = by; }
                    doScan(r, tx, ty);
                }
                break;
            }
            case ActKind::ScanAt: {
                int dx = std::abs(r.act.a - r.x), dy = std::abs(r.act.b - r.y);
                if (std::max(dx, dy) > rules_.scanRange) {
                    s[S_SEEN] = C_EMPTY; s[S_SEEN_DIR] = -1; r.ok = 0;
                } else {
                    int tx = r.act.a, ty = r.act.b, bx, by;
                    if (sightBlocked(r.x, r.y, tx, ty, bx, by)) { tx = bx; ty = by; }
                    doScan(r, tx, ty);
                }
                break;
            }
            default: break;
        }
    }

    // ---- 2. Turns and defend ----
    for (auto& r : robots_) {
        if (!r.alive) continue;
        if (r.act.kind == ActKind::Turn) { r.dir = ((r.act.a % 4) + 4) % 4; r.ok = 1; }
        else if (r.act.kind == ActKind::Defend) { r.defending = true; r.ok = 1; }
    }

    // ---- 3. Moves (simultaneous; collisions and swaps block everyone involved) ----
    std::vector<char>& mover = mover_;
    std::vector<char>& blocked = blocked_;
    std::vector<int>& mx = mx_;
    std::vector<int>& my = my_;
    std::fill(mover.begin(), mover.end(), 0);
    std::fill(blocked.begin(), blocked.end(), 0);
    std::fill(mx.begin(), mx.end(), 0);
    std::fill(my.begin(), my.end(), 0);
    for (int i = 0; i < n; ++i) {
        const Robot& r = robots_[i];
        if (!r.alive || r.act.kind != ActKind::Move) continue;
        mover[i] = 1;
        mx[i] = r.x + DX[r.dir];
        my[i] = r.y + DY[r.dir];
        if (!inBounds(mx[i], my[i]) || isWall(mx[i], my[i])) blocked[i] = 1;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < n && !changed; ++i) {
            if (!mover[i] || blocked[i]) continue;
            for (int j = 0; j < n; ++j) {
                if (j == i || !robots_[j].alive) continue;
                const bool jMoving = mover[j] && !blocked[j];
                if (robots_[j].x == mx[i] && robots_[j].y == my[i]) {
                    if (!jMoving) { blocked[i] = 1; changed = true; break; }
                    if (mx[j] == robots_[i].x && my[j] == robots_[i].y) { // swap
                        blocked[i] = blocked[j] = 1; changed = true; break;
                    }
                }
                if (jMoving && mx[j] == mx[i] && my[j] == my[i]) { // same destination
                    blocked[i] = blocked[j] = 1; changed = true; break;
                }
            }
        }
    }
    for (int i = 0; i < n; ++i) {
        if (!mover[i]) continue;
        Robot& r = robots_[i];
        if (!blocked[i]) { r.x = mx[i]; r.y = my[i]; r.ok = 1; }
        else r.ok = 0;
    }

    // ---- 4. Refuel (before damage, so a refuel can save a robot being hit this tick) ----
    for (int i = 0; i < n; ++i) {
        Robot& r = robots_[i];
        if (!r.alive || r.act.kind != ActKind::Refuel) continue;
        if (bat_[r.y * rules_.width + r.x]) {
            bat_[r.y * rules_.width + r.x] = 0;
            r.energy = rules_.maxEnergy;
            r.ok = 1;
            ++r.refuels;
            ev_.pickups.emplace_back(r.x, r.y);
        }
    }

    // ---- 5. Attacks resolve against post-move positions ----
    std::vector<int>& dmg = dmg_;
    std::vector<int>& lastAttacker = lastAttacker_;
    std::vector<int>& hitDir = hitDir_;
    std::fill(dmg.begin(), dmg.end(), 0);
    std::fill(lastAttacker.begin(), lastAttacker.end(), -1);
    std::fill(hitDir.begin(), hitDir.end(), -1);
    for (int i = 0; i < n; ++i) {
        Robot& r = robots_[i];
        if (!r.alive || r.act.kind != ActKind::Attack) continue;
        int d = r.act.a;
        if (d < 1 || d > rules_.attackRange) { r.ok = 0; continue; }
        int tx = r.x + DX[r.dir] * d, ty = r.y + DY[r.dir] * d, bx, by;
        if (sightBlocked(r.x, r.y, tx, ty, bx, by)) { r.tx = bx; r.ty = by; r.ok = 0; continue; } // wall in the way
        r.tx = tx; r.ty = ty;
        int t = robotAt(tx, ty);
        if (t < 0) { r.ok = 0; continue; }
        if (robots_[t].defending) {
            r.ok = 0;
            ev_.hits.push_back({i, t, false});
            continue;
        }
        dmg[t] += rules_.attackDamage;
        lastAttacker[t] = i;
        hitDir[t] = (r.dir + 2) % 4;
        r.ok = 1;
        r.damageDealt += rules_.attackDamage;
        robots_[t].damageTaken += rules_.attackDamage;
        ev_.hits.push_back({i, t, true});
    }

    // ---- 6. Upkeep, damage, deaths ----
    for (int i = 0; i < n; ++i) {
        Robot& r = robots_[i];
        if (!r.alive) continue;
        r.energy -= dmg[i];
        r.energy -= 1;
        if (r.energy <= 0) {
            r.energy = 0;
            r.alive = false;
            r.deathTick = tick_;
            ev_.deaths.push_back(i);
            if (lastAttacker[i] >= 0) ++robots_[lastAttacker[i]].kills;
        }
        r.vm.sense[S_ACT_OK] = r.ok;
        r.vm.sense[S_ATTACKED] = dmg[i] > 0 ? 1 : 0;
        r.vm.sense[S_HIT_DIR] = dmg[i] > 0 ? hitDir[i] : -1;
    }

    const int alive = aliveCount();
    if (n > 1 ? alive <= 1 : alive == 0) over_ = true;
    if (tick_ >= rules_.maxTicks) over_ = true;
    return !over_;
}

std::vector<int> Arena::ranks() const {
    const int n = (int)robots_.size();
    std::vector<int> survive(n), rank(n);
    for (int i = 0; i < n; ++i) survive[i] = robots_[i].alive ? INT_MAX : robots_[i].deathTick;
    for (int i = 0; i < n; ++i) {
        int better = 0;
        for (int j = 0; j < n; ++j) if (survive[j] > survive[i]) ++better;
        rank[i] = better + 1;
    }
    return rank;
}

} // namespace gb
