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
    batCount_ = 0;
    const int n = (int)progs.size();
    seed_ = seed;
    portalRng_.reseed(deriveSeed(seed, SS_PORTAL));
    players_ = (size_t)n;
    robots_.resize(n);
    pos_.resize(n);
    mover_.resize(n); blocked_.resize(n);
    mx_.resize(n); my_.resize(n); dmg_.resize(n); lastAttacker_.resize(n); hitDir_.resize(n);
    heard_.assign(n, 0);
    alert_.assign(n, -1);
    snaredNow_.assign(n, 0);

    thread_local std::vector<char> used;
    used.assign((size_t)rules_.width * rules_.height, 0);
    int openCount = 0;
    for (size_t i = 0; i < used.size(); ++i)
        if (!hasWalls_ || !wall_[i]) ++openCount;
    int placed = 0;
    auto randomFreeTile = [&](Rng& rng, int& x, int& y) -> bool {
        if (placed >= openCount) return false;
        for (int tries = 0; tries < 256; ++tries) {
            x = rng.below(rules_.width);
            y = rng.below(rules_.height);
            if (!used[y * rules_.width + x] && (!hasWalls_ || !wall_[y * rules_.width + x])) {
                used[y * rules_.width + x] = 1;
                ++placed;
                return true;
            }
        }
        int pick = rng.below(openCount - placed);
        for (int idx = 0; idx < rules_.width * rules_.height; ++idx) {
            if (used[idx] || (hasWalls_ && wall_[idx])) continue;
            if (pick-- == 0) {
                x = idx % rules_.width;
                y = idx / rules_.width;
                used[idx] = 1;
                ++placed;
                return true;
            }
        }
        return false;
    };

    for (int i = 0; i < n; ++i) {
        Robot& r = robots_[i];
        r.id = i;
        r.prog = progs[i];
        if (layout && i < (int)layout->robots.size()) {
            r.x = std::max(0, std::min(rules_.width - 1, layout->robots[i].x));
            r.y = std::max(0, std::min(rules_.height - 1, layout->robots[i].y));
            r.dir = ((layout->robots[i].dir % 4) + 4) % 4;
            const int idx = r.y * rules_.width + r.x;
            if (!used[idx] && (!hasWalls_ || !wall_[idx])) { used[idx] = 1; ++placed; }
        } else {
            if (!randomFreeTile(spawnRng, r.x, r.y)) { r.x = 0; r.y = 0; }
            r.dir = spawnRng.below(4);
        }
        r.energy = rules_.startEnergy;
        r.vm.load(progs[i], deriveSeed(seed, SS_BOT, (uint64_t)i));
        pos_[i] = {(int16_t)r.x, (int16_t)r.y, 1};
    }

    if (layout) {
        for (auto& b : layout->batteries)
            if (inBounds(b.first, b.second) && !bat_[b.second * rules_.width + b.first]) {
                bat_[b.second * rules_.width + b.first] = 1;
                ++batCount_;
            }
    } else {
        for (int i = 0; i < rules_.batteries; ++i) {
            int x, y;
            if (!randomFreeTile(batteryRng, x, y)) break;
            bat_[y * rules_.width + x] = 1;
            ++batCount_;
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
    const int W = rules_.width, H = rules_.height;
    if (x0 == x1 || y0 == y1) { // orthogonal fast path (ScanAhead, Attack, Turrets)
        const int sx = (x1 > x0) - (x1 < x0), sy = (y1 > y0) - (y1 < y0);
        int x = x0, y = y0;
        while (x != x1 || y != y1) {
            x += sx; y += sy;
            if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) return false;
            if (wall_[y * W + x]) { bx = x; by = y; return true; }
        }
        return false;
    }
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
        if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) return false;
        if (wall_[y * W + x]) { bx = x; by = y; return true; }
    }
    return false;
}

bool Arena::traceSight(int x0, int y0, int x1, int y1, int& bx, int& by) const {
    const bool checkSmoke = !clouds_.empty();
    if (!hasWalls_ && !checkSmoke) return false;
    const int W = rules_.width, H = rules_.height;
    if (x0 == x1 || y0 == y1) {
        const int sx = (x1 > x0) - (x1 < x0), sy = (y1 > y0) - (y1 < y0);
        int x = x0, y = y0;
        while (x != x1 || y != y1) {
            x += sx; y += sy;
            if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) return false;
            const int idx = y * W + x;
            if ((hasWalls_ && wall_[idx]) || (checkSmoke && smokeCount_[idx] > 0)) { bx = x; by = y; return true; }
        }
        return false;
    }
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, x = x0, y = y0;
    while (x != x1 || y != y1) {
        const int e2 = 2 * err;
        int nx = x, ny = y;
        if (e2 >= dy) { err += dy; nx += sx; }
        if (e2 <= dx) { err += dx; ny += sy; }
        if (hasWalls_ && nx != x && ny != y && isWall(nx, y) && isWall(x, ny)) { bx = nx; by = y; return true; }
        x = nx;
        y = ny;
        if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) return false;
        const int idx = y * W + x;
        if ((hasWalls_ && wall_[idx]) || (checkSmoke && smokeCount_[idx] > 0)) { bx = x; by = y; return true; }
    }
    return false;
}

int Arena::aliveCount() const { // players only
    int c = 0;
    for (size_t i = 0; i < players_; ++i) c += pos_[i].alive;
    return c;
}

int Arena::robotAt(int x, int y) const {
    const BotPos* p = pos_.data();
    const size_t n = pos_.size();
    for (size_t i = 0; i < n; ++i)
        if (p[i].alive && p[i].x == x && p[i].y == y) return (int)i;
    return -1;
}

void Arena::doScan(Robot& r, int x, int y) {
    int code = C_EMPTY, dir = -1;
    if (!inBounds(x, y) || (hasWalls_ && wall_[y * rules_.width + x])) {
        code = C_WALL;
    } else if (isSmoke(x, y) && !(x == r.x && y == r.y)) {
        code = C_SMOKE;
    } else {
        int o = robotAt(x, y);
        if (o >= 0 && o != r.id) { // a robot on its own side (its builder, its clone) reads as DECOY
            code = side(o) == side(r.id) ? C_DECOY : C_ENEMY;
            dir = robots_[o].dir;
        }
        else if (turretAt(x, y) >= 0) code = C_TURRET; // its own turret too; mines and snares stay hidden
        else if (chargerAt(x, y) >= 0) code = C_CHARGER;
        else if (bombAt(x, y) >= 0) code = C_BOMB;
        else if (harvesterAt(x, y) >= 0) code = C_HARVESTER;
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
    ev_.built.clear();
    ev_.wallHits.clear();
    ev_.broken.clear();
    ev_.mines.clear();
    ev_.clicks.clear();
    ev_.blasts.clear();
    ev_.turrets.clear();
    ev_.shots.clear();
    ev_.turretsGone.clear();
    ev_.tripped.clear();
    ev_.clonesGone.clear();
    ev_.portals.clear();
    ev_.shockwaves.clear();
    ev_.snared.clear();
    ev_.bombBlasts.clear();
    struck_.clear();
    shockwavers_.clear();
    const int n = (int)robots_.size(); // players and clones
    if ((int)mover_.size() != n) {     // clones joined or left last tick
        mover_.resize(n); blocked_.resize(n);
        mx_.resize(n); my_.resize(n); dmg_.resize(n); lastAttacker_.resize(n); hitDir_.resize(n);
        heard_.resize(n);
        alert_.resize(n);
        snaredNow_.resize(n);
    }
    std::fill(alert_.begin(), alert_.end(), -1);
    std::fill(heard_.begin(), heard_.end(), 0);
    std::fill(snaredNow_.begin(), snaredNow_.end(), 0);
    const int aliveAtStart = aliveCount();

    // ---- 1. Every living robot decides (scripts run; scans read the pre-move world) ----
    bool anyMove = false, anyRefuel = false, anyAttack = false, anyBuild = false, anyTurnDef = false;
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
        s[S_CLONE] = r.owner >= 0 ? 1 : 0;
        s[S_ISSHIELDED] = r.shieldTicks > 0 ? 1 : 0;

        bool tripped = false;
        r.act = r.vm.run(rules_.vmBudget, tripped);
        if (tripped) ++r.strikes;

        switch (r.act.kind) {
            case ActKind::Move: anyMove = true; break;
            case ActKind::Turn:
            case ActKind::Defend: anyTurnDef = true; break;
            case ActKind::Refuel: anyRefuel = true; break;
            case ActKind::Attack: anyAttack = true; break;
            case ActKind::Build: anyBuild = true; break;
            case ActKind::ScanAhead: {
                int d = r.act.a;
                if (d < 1 || d > rules_.scanRange) {
                    s[S_SEEN] = C_EMPTY; s[S_SEEN_DIR] = -1; r.ok = 0;
                } else {
                    // Walls and smoke block the view: report the first obstacle in the way.
                    int tx = r.x + DX[r.dir] * d, ty = r.y + DY[r.dir] * d, bx, by;
                    if (traceSight(r.x, r.y, tx, ty, bx, by)) { tx = bx; ty = by; }
                    doScan(r, tx, ty);
                }
                break;
            }
            case ActKind::ScanAt: {
                const int64_t dx = std::abs((int64_t)r.act.a - r.x), dy = std::abs((int64_t)r.act.b - r.y);
                if (std::max(dx, dy) > rules_.scanRange) {
                    s[S_SEEN] = C_EMPTY; s[S_SEEN_DIR] = -1; r.ok = 0;
                } else {
                    int tx = r.act.a, ty = r.act.b, bx, by;
                    if (traceSight(r.x, r.y, tx, ty, bx, by)) { tx = bx; ty = by; }
                    doScan(r, tx, ty);
                }
                break;
            }
            default: break;
        }
    }

    // ---- 2. Turns and defend ----
    if (anyTurnDef) {
        for (auto& r : robots_) {
            if (!r.alive) continue;
            if (r.act.kind == ActKind::Turn) { r.dir = (int)((uint32_t)r.act.a & 3u); r.ok = 1; }
            else if (r.act.kind == ActKind::Defend) { r.defending = true; r.ok = 1; }
        }
    }

    // ---- 3. Moves (simultaneous; collisions and swaps block everyone involved) ----
    std::vector<char>& mover = mover_;
    std::vector<char>& blocked = blocked_;
    std::vector<int>& mx = mx_;
    std::vector<int>& my = my_;
    std::fill(mover.begin(), mover.end(), 0);
    std::fill(blocked.begin(), blocked.end(), 0);
    if (anyMove) {
        for (int i = 0; i < n; ++i) {
            const Robot& r = robots_[i];
            if (!r.alive || r.act.kind != ActKind::Move) continue;
            mover[i] = 1;
            mx[i] = r.x + DX[r.dir];
            my[i] = r.y + DY[r.dir];
            if (r.snared > 0 || !inBounds(mx[i], my[i]) || isWall(mx[i], my[i]) || turretAt(mx[i], my[i]) >= 0)
                blocked[i] = 1;
        }
        for (bool changed = true; changed;) {
            changed = false;
            for (int i = 0; i < n && !changed; ++i) {
                if (!mover[i] || blocked[i]) continue;
                for (int j = 0; j < n; ++j) {
                    if (j == i || !pos_[j].alive) continue;
                    const bool jMoving = mover[j] && !blocked[j];
                    if (pos_[j].x == mx[i] && pos_[j].y == my[i]) {
                        if (!jMoving) { blocked[i] = 1; changed = true; break; }
                        if (mx[j] == pos_[i].x && my[j] == pos_[i].y) { // swap
                            blocked[i] = blocked[j] = 1; changed = true; break;
                        }
                    }
                    if (jMoving && mx[j] == mx[i] && my[j] == my[i]) { // same destination: block all movers targeting it
                        const int dtx = mx[i], dty = my[i];
                        for (int k = 0; k < n; ++k)
                            if (mover[k] && !blocked[k] && mx[k] == dtx && my[k] == dty) blocked[k] = 1;
                        changed = true; break;
                    }
                }
            }
        }
        for (int i = 0; i < n; ++i) {
            if (!mover[i]) continue;
            Robot& r = robots_[i];
            if (!blocked[i]) {
                r.x = mx[i]; r.y = my[i]; r.ok = 1;
                pos_[i].x = (int16_t)r.x; pos_[i].y = (int16_t)r.y;
            } else r.ok = 0;
        }
    }

    // ---- 3b. Mines stepped on click (they go off next tick), then builds (after moves,
    //          so a robot stepping onto the tile blocks a build there) ----
    if (anyMove && (!trip_.empty() || !mine_.empty() || !snare_.empty())) stepOnMines();
    if (anyBuild) resolveBuilds();

    // ---- 4. Refuel (before damage, so a refuel can save a robot being hit this tick) ----
    if (anyRefuel && batCount_ > 0) {
        for (int i = 0; i < n; ++i) {
            Robot& r = robots_[i];
            if (!r.alive || r.act.kind != ActKind::Refuel || r.owner >= 0) continue; // clones cannot refuel
            if (bat_[r.y * rules_.width + r.x]) {
                bat_[r.y * rules_.width + r.x] = 0;
                --batCount_;
                r.energy = rules_.maxEnergy;
                r.ok = 1;
                ++r.refuels;
                ev_.pickups.emplace_back(r.x, r.y);
            }
        }
    }
    // Chargers feed every player within charge_range (a square, no action needed), up to max
    // energy. When a charger cannot cover everyone it splits what is left in proportion, so the
    // robot order never matters. Clones are not charged.
    if (!chargers_.empty()) {
        size_t cw = 0;
        for (size_t k = 0; k < chargers_.size(); ++k) {
            Charger& c = chargers_[k];
            int want[64], who[64], m = 0, total = 0;
            for (size_t i = 0; i < players_ && m < 64; ++i) {
                const Robot& r = robots_[i];
                if (!r.alive || std::max(std::abs(r.x - c.x), std::abs(r.y - c.y)) > rules_.chargeRange) continue;
                const int w = std::max(0, std::min(rules_.chargeRate, rules_.maxEnergy - r.energy));
                if (w == 0) continue;
                want[m] = w;
                who[m++] = (int)i;
                total += w;
            }
            if (total > 0) {
                int given = 0;
                for (int j = 0; j < m; ++j) {
                    const int g = total <= c.left ? want[j] : (int)((int64_t)want[j] * c.left / total);
                    robots_[who[j]].energy += g;
                    robots_[who[j]].charged += g;
                    given += g;
                }
                c.left -= given;
                if (given == 0 && total > c.left) c.left = 0; // a remainder too small to split
            }
            if (c.left <= 0) {
                robots_[c.owner].chargerUp = 0;
                ev_.turretsGone.emplace_back(c.x, c.y); // "removed" marker for viewers
            } else {
                if (cw != k) chargers_[cw] = c;
                ++cw;
            }
        }
        chargers_.resize(cw);
    }
    // Harvesters feed only their own builder (anywhere on the map) up to maxEnergy, until
    // their startEnergy pool runs dry (then destroyed) or the owner dies.
    if (!harvesters_.empty()) {
        size_t hw = 0;
        for (size_t k = 0; k < harvesters_.size(); ++k) {
            Harvester& h = harvesters_[k];
            Robot& owner = robots_[h.owner];
            if (!owner.alive) {
                owner.harvesterUp = 0;
                ev_.turretsGone.emplace_back(h.x, h.y);
                continue;
            }
            const int give = std::min(std::min(rules_.harvesterRate, h.left), std::max(0, rules_.maxEnergy - owner.energy));
            if (give > 0) {
                owner.energy += give;
                owner.harvested += give;
                h.left -= give;
            }
            if (h.left <= 0) {
                owner.harvesterUp = 0;
                ev_.turretsGone.emplace_back(h.x, h.y);
            } else {
                if (hw != k) harvesters_[hw] = h;
                ++hw;
            }
        }
        harvesters_.resize(hw);
    }

    // ---- 5. Attacks and shockwaves resolve against post-move/post-portal positions ----
    std::vector<int>& dmg = dmg_;
    std::vector<int>& lastAttacker = lastAttacker_;
    std::vector<int>& hitDir = hitDir_;
    std::fill(dmg.begin(), dmg.end(), 0);
    std::fill(lastAttacker.begin(), lastAttacker.end(), -1);
    std::fill(hitDir.begin(), hitDir.end(), -1);
    turretGone_.assign(turrets_.size(), 0);      // destroyed or fired: removed after this phase
    chargerGone_.assign(chargers_.size(), 0);    // destroyed by attacks
    bombGone_.assign(bombs_.size(), 0);          // 1 = defused/destroyed, 2 = detonated
    harvesterGone_.assign(harvesters_.size(), 0);
    auto absorbHit = [&](int target) -> bool {
        Robot& tr = robots_[target];
        if (tr.defending) return true;
        if (tr.shieldTicks > 0) {
            tr.shieldTicks = 0;
            ++tr.shieldBlocks;
            return true;
        }
        return false;
    };
    auto dirToward = [](int fx, int fy, int tx, int ty) -> int {
        const int dx = tx - fx, dy = ty - fy;
        if (dx == 0 && dy == 0) return -1;
        return std::abs(dx) >= std::abs(dy) ? (dx > 0 ? 1 : 3) : (dy > 0 ? 2 : 0);
    };
    if (anyAttack) {
        for (int i = 0; i < n; ++i) {
            Robot& r = robots_[i];
            if (!r.alive || r.act.kind != ActKind::Attack) continue;
            int d = r.act.a;
            if (d < 1 || d > rules_.attackRange) { r.ok = 0; continue; }
            int tx = r.x + DX[r.dir] * d, ty = r.y + DY[r.dir] * d, bx, by;
            if (sightBlocked(r.x, r.y, tx, ty, bx, by)) { // wall in the way
                r.tx = bx; r.ty = by; r.ok = 0;
                const int t = by * rules_.width + bx;
                if (!hp_.empty() && hp_[t] > 0) { r.ok = 1; struck_.emplace_back(i, t); } // a built wall takes the hit
                continue;
            }
            r.tx = tx; r.ty = ty;
            int t = robotAt(tx, ty);
            if (t < 0) {
                const int k = turretAt(tx, ty), ck = chargerAt(tx, ty), bk = bombAt(tx, ty), hk = harvesterAt(tx, ty);
                if (k >= 0) turretGone_[k] = 1;
                if (ck >= 0) chargerGone_[ck] = 1;
                if (bk >= 0) bombGone_[bk] = 1;
                if (hk >= 0) harvesterGone_[hk] = 1;
                r.ok = (k >= 0 || ck >= 0 || bk >= 0 || hk >= 0) ? 1 : 0;
                continue;
            }
            if (side(t) == side(i)) { r.ok = 0; continue; } // no friendly fire between a player and its clones
            if (absorbHit(t)) {
                r.ok = 0;
                ev_.hits.push_back({i, t, false, tx, ty});
                continue;
            }
            dmg[t] += rules_.attackDamage;
            lastAttacker[t] = side(i); // a clone's hits (and kills) count for its builder
            hitDir[t] = (r.dir + 2) & 3;
            r.ok = 1;
            if (robots_[t].owner < 0) robots_[side(i)].damageDealt += rules_.attackDamage; // hitting a clone scores nothing
            robots_[t].damageTaken += rules_.attackDamage;
            ev_.hits.push_back({i, t, true, tx, ty});
        }
    }
    // Shockwaves count as attacks with Chebyshev radius shockwaveRange (blocked by walls, defend, or shield).
    for (int i : shockwavers_) {
        Robot& r = robots_[i];
        const int R = rules_.shockwaveRange;
        ev_.shockwaves.push_back({i, r.x, r.y, R});
        for (int t = 0; t < n; ++t) {
            if (!robots_[t].alive || side(t) == side(i)) continue;
            if (std::max(std::abs(robots_[t].x - r.x), std::abs(robots_[t].y - r.y)) > R) continue;
            int bx, by;
            if (sightBlocked(r.x, r.y, robots_[t].x, robots_[t].y, bx, by)) continue;
            if (absorbHit(t)) {
                ev_.hits.push_back({i, t, false, robots_[t].x, robots_[t].y});
                continue;
            }
            dmg[t] += rules_.attackDamage;
            lastAttacker[t] = side(i);
            hitDir[t] = dirToward(robots_[t].x, robots_[t].y, r.x, r.y);
            if (robots_[t].owner < 0) robots_[side(i)].damageDealt += rules_.attackDamage;
            robots_[t].damageTaken += rules_.attackDamage;
            ++robots_[side(i)].shockwaveHits;
            ev_.hits.push_back({i, t, true, robots_[t].x, robots_[t].y});
        }
        int bx, by;
        for (size_t k = 0; k < turrets_.size(); ++k)
            if (turrets_[k].owner != side(i) &&
                std::max(std::abs(turrets_[k].x - r.x), std::abs(turrets_[k].y - r.y)) <= R &&
                !sightBlocked(r.x, r.y, turrets_[k].x, turrets_[k].y, bx, by))
                turretGone_[k] = 1;
        for (size_t k = 0; k < chargers_.size(); ++k)
            if (chargers_[k].owner != side(i) &&
                std::max(std::abs(chargers_[k].x - r.x), std::abs(chargers_[k].y - r.y)) <= R &&
                !sightBlocked(r.x, r.y, chargers_[k].x, chargers_[k].y, bx, by))
                chargerGone_[k] = 1;
        for (size_t k = 0; k < bombs_.size(); ++k)
            if (bombs_[k].owner != side(i) &&
                std::max(std::abs(bombs_[k].x - r.x), std::abs(bombs_[k].y - r.y)) <= R &&
                !sightBlocked(r.x, r.y, bombs_[k].x, bombs_[k].y, bx, by))
                bombGone_[k] = 1;
        for (size_t k = 0; k < harvesters_.size(); ++k)
            if (harvesters_[k].owner != side(i) &&
                std::max(std::abs(harvesters_[k].x - r.x), std::abs(harvesters_[k].y - r.y)) <= R &&
                !sightBlocked(r.x, r.y, harvesters_[k].x, harvesters_[k].y, bx, by))
                harvesterGone_[k] = 1;
    }

    breakWalls();

    // ---- 5b. Mines that clicked last tick go off; turrets fire; bombs whose fuse expired
    //          detonate. All use post-move positions and are blocked by defend or shield. ----
    if (!clicks_.empty()) {
        size_t kw = 0;
        const int W = rules_.width;
        for (size_t c = 0; c < clicks_.size(); ++c) {
            const Click k = clicks_[c];
            if (k.tick >= tick_) {
                if (kw != c) clicks_[kw] = k;
                ++kw;
                continue;
            }
            bool landed = false;
            const bool victimAlive = k.victim >= 0 && robots_[k.victim].alive;
            if (victimAlive && !absorbHit(k.victim)) {
                dmg[k.victim] += rules_.attackDamage;
                lastAttacker[k.victim] = k.owner;
                if (robots_[k.victim].owner < 0) robots_[k.owner].damageDealt += rules_.attackDamage;
                robots_[k.victim].damageTaken += rules_.attackDamage;
                ++robots_[k.owner].mineHits;
                landed = true;
            }
            mine_[k.tile] = -1;
            --robots_[k.owner].minesUp;
            ev_.blasts.push_back({k.tile % W, k.tile / W, victimAlive ? k.victim : -1, landed});
        }
        clicks_.resize(kw);
    }
    for (size_t k = 0; k < turrets_.size(); ++k) {
        const Turret& tu = turrets_[k];
        if (tu.placed >= tick_) continue; // built this tick: fires from the next one
        int target = -1, from = -1; // nearest robot in a straight line, then north, east, south, west
        for (int d = 1; d <= rules_.attackRange && target < 0; ++d)
            for (int dir = 0; dir < 4 && target < 0; ++dir) {
                const int x = tu.x + DX[dir] * d, y = tu.y + DY[dir] * d;
                int bx, by;
                if (!inBounds(x, y) || sightBlocked(tu.x, tu.y, x, y, bx, by)) continue;
                const int o = robotAt(x, y);
                if (o >= 0 && side(o) != tu.owner) { target = o; from = dir; } // enemy clones too
            }
        if (target < 0) continue;
        const bool landed = !absorbHit(target);
        if (landed) {
            dmg[target] += rules_.attackDamage;
            lastAttacker[target] = tu.owner;
            hitDir[target] = (from + 2) & 3;
            if (robots_[target].owner < 0) robots_[tu.owner].damageDealt += rules_.attackDamage;
            robots_[target].damageTaken += rules_.attackDamage;
            ++robots_[tu.owner].turretHits;
            turretGone_[k] = 1; // a turret is spent once a shot lands
        }
        ev_.shots.push_back({tu.x, tu.y, target, landed, robots_[target].x, robots_[target].y});
    }
    for (size_t k = 0; k < bombs_.size(); ++k) {
        if (bombGone_[k]) continue; // defused by an attack or shockwave this tick
        const Bomb& b = bombs_[k];
        if (tick_ - b.placed < rules_.bombFuse) continue;
        bombGone_[k] = 2; // detonated
        const int R = rules_.bombRange;
        ev_.bombBlasts.push_back({b.x, b.y, b.owner, R});
        for (int t = 0; t < n; ++t) {
            if (!robots_[t].alive || side(t) == b.owner) continue;
            if (std::max(std::abs(robots_[t].x - b.x), std::abs(robots_[t].y - b.y)) > R) continue;
            int bx, by;
            if (sightBlocked(b.x, b.y, robots_[t].x, robots_[t].y, bx, by)) continue;
            if (absorbHit(t)) {
                ev_.hits.push_back({b.owner, t, false, robots_[t].x, robots_[t].y});
                continue;
            }
            dmg[t] += rules_.attackDamage;
            lastAttacker[t] = b.owner;
            const int hd = dirToward(robots_[t].x, robots_[t].y, b.x, b.y);
            if (hd >= 0) hitDir[t] = hd;
            if (robots_[t].owner < 0) robots_[b.owner].damageDealt += rules_.attackDamage;
            robots_[t].damageTaken += rules_.attackDamage;
            ++robots_[b.owner].bombHits;
            ev_.hits.push_back({b.owner, t, true, robots_[t].x, robots_[t].y});
        }
        int bx, by;
        for (size_t j = 0; j < turrets_.size(); ++j)
            if (turrets_[j].owner != b.owner &&
                std::max(std::abs(turrets_[j].x - b.x), std::abs(turrets_[j].y - b.y)) <= R &&
                !sightBlocked(b.x, b.y, turrets_[j].x, turrets_[j].y, bx, by))
                turretGone_[j] = 1;
        for (size_t j = 0; j < chargers_.size(); ++j)
            if (chargers_[j].owner != b.owner &&
                std::max(std::abs(chargers_[j].x - b.x), std::abs(chargers_[j].y - b.y)) <= R &&
                !sightBlocked(b.x, b.y, chargers_[j].x, chargers_[j].y, bx, by))
                chargerGone_[j] = 1;
        for (size_t j = 0; j < harvesters_.size(); ++j)
            if (harvesters_[j].owner != b.owner &&
                std::max(std::abs(harvesters_[j].x - b.x), std::abs(harvesters_[j].y - b.y)) <= R &&
                !sightBlocked(b.x, b.y, harvesters_[j].x, harvesters_[j].y, bx, by))
                harvesterGone_[j] = 1;
    }
    if (!turrets_.empty()) {
        size_t w = 0;
        for (size_t k = 0; k < turrets_.size(); ++k) {
            if (turretGone_[k]) {
                robots_[turrets_[k].owner].turretUp = 0;
                ev_.turretsGone.emplace_back(turrets_[k].x, turrets_[k].y);
            } else {
                turrets_[w++] = turrets_[k];
            }
        }
        turrets_.resize(w);
    }
    if (!chargers_.empty()) {
        size_t w = 0;
        for (size_t k = 0; k < chargers_.size(); ++k) {
            if (chargerGone_[k]) {
                robots_[chargers_[k].owner].chargerUp = 0;
                ev_.turretsGone.emplace_back(chargers_[k].x, chargers_[k].y);
            } else {
                chargers_[w++] = chargers_[k];
            }
        }
        chargers_.resize(w);
    }
    if (!bombs_.empty()) {
        size_t w = 0;
        for (size_t k = 0; k < bombs_.size(); ++k) {
            if (bombGone_[k]) {
                --robots_[bombs_[k].owner].bombsUp;
                if (bombGone_[k] == 1) ev_.turretsGone.emplace_back(bombs_[k].x, bombs_[k].y);
            } else {
                bombs_[w++] = bombs_[k];
            }
        }
        bombs_.resize(w);
    }
    if (!harvesters_.empty()) {
        size_t w = 0;
        for (size_t k = 0; k < harvesters_.size(); ++k) {
            if (harvesterGone_[k]) {
                robots_[harvesters_[k].owner].harvesterUp = 0;
                ev_.turretsGone.emplace_back(harvesters_[k].x, harvesters_[k].y);
            } else {
                harvesters_[w++] = harvesters_[k];
            }
        }
        harvesters_.resize(w);
    }
    // Smoke clears after smoke_ticks ticks (scans see it on the smoke_ticks ticks after the build).
    if (!clouds_.empty()) {
        const int W = rules_.width;
        size_t cw = 0;
        for (size_t k = 0; k < clouds_.size(); ++k) {
            if (tick_ - clouds_[k].placed >= rules_.smokeTicks) {
                --robots_[clouds_[k].owner].smokesUp;
                for (int i = 0; i < clouds_[k].n; ++i) --smokeCount_[clouds_[k].y[i] * W + clouds_[k].x[i]];
            } else {
                if (cw != k) clouds_[cw] = clouds_[k];
                ++cw;
            }
        }
        clouds_.resize(cw);
    }

    // ---- 6. Upkeep, damage, deaths ----
    for (int i = 0; i < n; ++i) {
        Robot& r = robots_[i];
        if (!r.alive) continue;
        r.energy -= dmg[i];
        r.energy -= 1;
        if (r.snared > 0 && !snaredNow_[i]) --r.snared;
        if (r.shieldTicks > 0) --r.shieldTicks;
        if (r.energy <= 0) {
            r.energy = 0;
            r.alive = false;
            r.shieldTicks = 0;
            r.snared = 0;
            pos_[i].alive = 0;
            r.deathTick = tick_;
            if (r.owner < 0) ev_.deaths.push_back(i);
            else ev_.clonesGone.emplace_back(r.x, r.y);
            if (r.owner >= 0) { // a clone: no kill credit; its builder may build another
                if (lastAttacker[i] >= 0) ++robots_[r.owner].decoysStruck;
            } else if (lastAttacker[i] >= 0) {
                ++robots_[lastAttacker[i]].kills;
            }
        }
        r.vm.sense[S_ACT_OK] = r.ok;
        r.vm.sense[S_ATTACKED] = dmg[i] > 0 ? 1 : 0;
        r.vm.sense[S_HIT_DIR] = dmg[i] > 0 ? hitDir[i] : -1;
        if (snaredNow_[i]) { r.vm.sense[S_SEEN] = C_SNARE; r.vm.sense[S_SEEN_DIR] = -1; }
        if (heard_[i]) { r.vm.sense[S_SEEN] = C_MINE; r.vm.sense[S_SEEN_DIR] = -1; } // a mine clicked underfoot
        r.vm.sense[S_TRIPX] = alert_[i] >= 0 ? alert_[i] % rules_.width : -1;
        r.vm.sense[S_TRIPY] = alert_[i] >= 0 ? alert_[i] / rules_.width : -1;
        r.vm.sense[S_ISSHIELDED] = r.shieldTicks > 0 ? 1 : 0;
    }
    if (!harvesters_.empty()) { // remove harvesters whose owner died this tick
        size_t hw = 0;
        for (size_t k = 0; k < harvesters_.size(); ++k) {
            if (!robots_[harvesters_[k].owner].alive) {
                robots_[harvesters_[k].owner].harvesterUp = 0;
                ev_.turretsGone.emplace_back(harvesters_[k].x, harvesters_[k].y);
            } else {
                if (hw != k) harvesters_[hw] = harvesters_[k];
                ++hw;
            }
        }
        harvesters_.resize(hw);
    }

    if (robots_.size() > players_ || !pending_.empty()) spawnClones();

    const int alive = aliveCount();
    const int np = (int)players_;
    if (np > 1 ? alive <= 1 : alive == 0) over_ = true;
    if (tick_ >= rules_.maxTicks) over_ = true;
    return !over_;
}

int Arena::turretAt(int x, int y) const {
    for (size_t k = 0; k < turrets_.size(); ++k)
        if (turrets_[k].x == x && turrets_[k].y == y) return (int)k;
    return -1;
}

// End of a tick: clones of dead players, and dead clones, leave the arena; clones built this
// tick join it. A clone is a copy of its builder's script, started fresh, with its own rand()
// stream. It cannot refuel or build, never places or scores, and its hits count for its builder.
void Arena::spawnClones() {
    if (robots_.size() > players_) {
        remap_.assign(robots_.size(), -1);
        size_t w = players_;
        for (size_t i = 0; i < players_; ++i) remap_[i] = (int)i;
        for (size_t i = players_; i < robots_.size(); ++i) {
            Robot& c = robots_[i];
            if (c.alive && !robots_[c.owner].alive) { // its builder died: it goes too, uncredited
                c.alive = false;
                ev_.clonesGone.emplace_back(c.x, c.y);
            }
            if (!c.alive) {
                --robots_[c.owner].decoysUp;
                continue;
            }
            remap_[i] = (int)w;
            if (w != i) {
                robots_[w] = std::move(robots_[i]);
                pos_[w] = pos_[i];
            }
            robots_[w].id = (int)w;
            ++w;
        }
        robots_.resize(w);
        pos_.resize(w);
        for (size_t k = 0; k < clicks_.size(); ++k) { // mines a vanished clone set off still detonate next tick (unlanded)
            if (clicks_[k].victim >= 0) clicks_[k].victim = remap_[clicks_[k].victim];
        }
    }
    for (auto& p : pending_) {
        Robot& b = robots_[p.owner];
        if (!b.alive || robotAt(p.x, p.y) >= 0) { --b.decoysUp; continue; }
        Robot c;
        c.id = (int)robots_.size();
        c.owner = p.owner;
        c.name = b.name;
        c.prog = b.prog;
        c.x = p.x;
        c.y = p.y;
        c.dir = p.dir;
        c.energy = std::max(1, rules_.decoyEnergy);
        c.vm.load(b.prog, deriveSeed(seed_, SS_BOT, 1000 + (uint64_t)clonesMade_++));
        c.vm.sense[S_CLONE] = 1;
        robots_.push_back(std::move(c));
        pos_.push_back({(int16_t)p.x, (int16_t)p.y, 1});
    }
    pending_.clear();
}

int Arena::chargerAt(int x, int y) const {
    for (size_t k = 0; k < chargers_.size(); ++k)
        if (chargers_[k].x == x && chargers_[k].y == y) return (int)k;
    return -1;
}

int Arena::bombAt(int x, int y) const {
    for (size_t k = 0; k < bombs_.size(); ++k)
        if (bombs_[k].x == x && bombs_[k].y == y) return (int)k;
    return -1;
}

int Arena::harvesterAt(int x, int y) const {
    for (size_t k = 0; k < harvesters_.size(); ++k)
        if (harvesters_[k].x == x && harvesters_[k].y == y) return (int)k;
    return -1;
}

bool Arena::tileFree(int x, int y) const {
    return inBounds(x, y) && !isWall(x, y) && !bat_[y * rules_.width + x] && robotAt(x, y) < 0 &&
           mineAt(x, y) < 0 && turretAt(x, y) < 0 && chargerAt(x, y) < 0 &&
           tripAt(x, y) < 0 && snareAt(x, y) < 0 && bombAt(x, y) < 0 && harvesterAt(x, y) < 0;
}

// A robot that moved onto another robot's mine hears it click: seen becomes MINE, and the
// mine goes off on the next tick. Its own mines do nothing. A clicked mine clicks only once.
void Arena::stepOnMines() {
    const int W = rules_.width;
    if (!trip_.empty()) // tripwires: the owner learns the tile (tripx, tripy); the enemy learns nothing
        for (int i = 0; i < (int)robots_.size(); ++i) {
            const Robot& r = robots_[i];
            if (!r.alive || !mover_[i] || blocked_[i]) continue;
            const int t = r.y * W + r.x, owner = trip_[t];
            if (owner < 0 || owner == side(i)) continue;
            if (alert_[owner] < 0) alert_[owner] = t;
            ++robots_[owner].alerts;
            ev_.tripped.emplace_back(r.x, r.y);
        }
    if (!snare_.empty()) // snares: consumed on trigger, root the victim for snareTicks (blocks move/portal)
        for (int i = 0; i < (int)robots_.size(); ++i) {
            Robot& r = robots_[i];
            if (!r.alive || !mover_[i] || blocked_[i]) continue;
            const int t = r.y * W + r.x, owner = snare_[t];
            if (owner < 0 || owner == side(i)) continue;
            snare_[t] = -1;
            --robots_[owner].snaresUp;
            ++robots_[owner].snareHits;
            r.snared = std::max(r.snared, std::max(1, rules_.snareTicks));
            snaredNow_[i] = 1;
            ev_.snared.emplace_back(r.x, r.y);
        }
    if (mine_.empty()) return;
    for (int i = 0; i < (int)robots_.size(); ++i) {
        const Robot& r = robots_[i];
        if (!r.alive || !mover_[i] || blocked_[i]) continue;
        const int t = r.y * W + r.x, owner = mine_[t];
        if (owner < 0 || owner == side(i)) continue;
        bool clicked = false;
        for (auto& c : clicks_) clicked = clicked || c.tile == t;
        if (clicked) continue;
        clicks_.push_back({t, i, owner, tick_});
        heard_[i] = 1;
        ev_.clicks.emplace_back(r.x, r.y);
    }
}

// "build wall|mine|turret": on the tile ahead. It fails when building is off, the type is
// unknown, the robot is at its limit for that type (build_max walls, mine_max mines, one
// turret), it has no more than build_cost + 1 energy (so a build alone never kills), or the
// tile is off the map or holds a wall, battery, mine, turret or (after this tick's moves) a
// robot. Two robots building on one tile both fail. Energy is spent only on success.
void Arena::resolveBuilds() {
    const int n = (int)robots_.size(), W = rules_.width;
    bool any = false;
    for (auto& r : robots_) any = any || (r.alive && r.act.kind == ActKind::Build);
    if (!any) return;
    std::vector<int>& tile = mx_; // moves are done with these; reuse them
    std::vector<char>& clash = blocked_;
    std::vector<int> jumpers;     // robots using a portal this tick, in robot order
    for (int i = 0; i < n; ++i) {
        tile[i] = -1;
        clash[i] = 0;
        Robot& r = robots_[i];
        if (!r.alive || r.act.kind != ActKind::Build) continue;
        r.ok = 0;
        if (r.owner >= 0) continue; // clones cannot build
        if (r.act.a == C_PORTAL) { // needs no tile ahead: it moves the builder itself (blocked while snared)
            if ((rules_.buildAllowed & (1 << 7)) && rules_.buildCost > 0 && r.snared == 0 &&
                r.portals < rules_.portalMax && r.energy > rules_.buildCost + 1)
                jumpers.push_back(i);
            continue;
        }
        if (r.act.a == C_SHOCKWAVE) { // self-centered AoE attack (resolved in Phase 5)
            if ((rules_.buildAllowed & (1 << 8)) && rules_.buildCost > 0 && r.shockwaves < rules_.shockwaveMax &&
                r.energy > rules_.buildCost + 1) {
                r.energy -= rules_.buildCost;
                r.ok = 1;
                ++r.shockwaves;
                shockwavers_.push_back(i);
            }
            continue;
        }
        if (r.act.a == C_SHIELD) { // self-buff: no battle limit, lasts shieldTicks or 1 absorbed hit
            if ((rules_.buildAllowed & (1 << 12)) && rules_.buildCost > 0 && r.shieldTicks == 0 &&
                r.energy > rules_.buildCost + 1) {
                r.energy -= rules_.buildCost;
                r.ok = 1;
                ++r.shieldsBuilt;
                r.shieldTicks = std::max(1, rules_.shieldTicks);
            }
            continue;
        }
        const int tx = r.x + DX[r.dir], ty = r.y + DY[r.dir];
        if (!inBounds(tx, ty)) continue;
        r.tx = tx;
        r.ty = ty;
        const int what = r.act.a;
        const int bit = what == C_WALL                               ? 0
                        : what >= C_MINE && what <= C_SMOKE          ? what - C_MINE + 1
                        : what >= C_SNARE && what <= C_HARVESTER     ? what - C_SNARE + 9
                                                                     : -1;
        if (bit < 0 || !(rules_.buildAllowed & (1 << bit))) continue; // not allowed in this battle
        const bool room = what == C_WALL        ? r.wallsUp < rules_.buildMax
                          : what == C_MINE      ? r.minesUp < rules_.mineMax
                          : what == C_TURRET    ? r.turretUp == 0
                          : what == C_DECOY     ? r.decoysUp < rules_.decoyMax
                          : what == C_CHARGER   ? r.chargerUp == 0 && r.chargersBuilt < rules_.chargerTotal
                          : what == C_TRIPWIRE  ? r.tripsBuilt < rules_.tripMax
                          : what == C_SMOKE     ? r.smokesUp < rules_.smokeMax
                          : what == C_SNARE     ? r.snaresUp < rules_.snareMax
                          : what == C_BOMB      ? r.bombsUp < rules_.bombMax
                          : what == C_HARVESTER ? r.harvesterUp == 0 && r.harvestersBuilt < rules_.harvesterTotal
                                                : false;
        if (rules_.buildCost <= 0 || !room || r.energy <= rules_.buildCost + 1) continue;
        if (what == C_SMOKE ? isWall(tx, ty) : !tileFree(tx, ty)) continue; // smoke can drift over anything else
        tile[i] = ty * W + tx;
    }
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j)
            if (tile[i] >= 0 && tile[i] == tile[j]) clash[i] = clash[j] = 1;
    const size_t cells = (size_t)W * rules_.height;
    // Apply non-smoke builds first so same-tick built walls always block smoke wings regardless of robot order.
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < n; ++i) {
            if (tile[i] < 0 || clash[i]) continue;
            Robot& r = robots_[i];
            const bool isSmokeBuild = r.act.a == C_SMOKE;
            if ((pass == 0) == isSmokeBuild) continue;
            const int t = tile[i], x = t % W, y = t / W;
            r.energy -= rules_.buildCost;
            r.ok = 1;
            if (r.act.a == C_WALL) {
                if (wall_.empty()) wall_.assign(cells, 0);
                if (hp_.empty()) {
                    hp_.assign(cells, 0);
                    owner_.assign(cells, -1);
                }
                hasWalls_ = true;
                wall_[t] = 1;
                hp_[t] = std::max(1, rules_.wallHits);
                owner_[t] = i;
                ++r.wallsBuilt;
                ++r.wallsUp;
                ev_.built.emplace_back(x, y);
            } else if (r.act.a == C_MINE) {
                if (mine_.empty()) mine_.assign(cells, -1);
                mine_[t] = i;
                ++r.minesLaid;
                ++r.minesUp;
                ev_.mines.push_back({x, y, i});
            } else if (r.act.a == C_TURRET) {
                turrets_.push_back({x, y, i, tick_});
                ++r.turretsBuilt;
                r.turretUp = 1;
                ev_.turrets.push_back({x, y, i});
            } else if (r.act.a == C_DECOY) { // a clone joins at the end of the tick
                pending_.push_back({x, y, r.dir, i});
                ++r.decoysBuilt;
                ++r.decoysUp;
            } else if (r.act.a == C_CHARGER) {
                chargers_.push_back({x, y, i, std::max(1, rules_.chargeAmount)});
                ++r.chargersBuilt;
                r.chargerUp = 1;
            } else if (r.act.a == C_TRIPWIRE) {
                if (trip_.empty()) trip_.assign(cells, -1);
                trip_[t] = i;
                ++r.tripsBuilt;
            } else if (r.act.a == C_SNARE) {
                if (snare_.empty()) snare_.assign(cells, -1);
                snare_[t] = i;
                ++r.snaresLaid;
                ++r.snaresUp;
            } else if (r.act.a == C_BOMB) {
                bombs_.push_back({x, y, i, tick_});
                ++r.bombsLaid;
                ++r.bombsUp;
            } else if (r.act.a == C_HARVESTER) {
                harvesters_.push_back({x, y, i, std::max(1, rules_.startEnergy)});
                ++r.harvestersBuilt;
                r.harvesterUp = 1;
            } else { // smoke: the tile ahead and its two neighbours across the robot's facing
                if (smokeCount_.empty()) smokeCount_.assign(cells, 0);
                Cloud c{i, tick_, 0, {}, {}};
                const int px = DX[(r.dir + 1) & 3], py = DY[(r.dir + 1) & 3];
                for (int s = 0; s < 3; ++s) {
                    const int sx = x + (s == 1 ? px : s == 2 ? -px : 0), sy = y + (s == 1 ? py : s == 2 ? -py : 0);
                    if (!inBounds(sx, sy) || isWall(sx, sy)) continue;
                    c.x[c.n] = sx;
                    c.y[c.n] = sy;
                    ++smokeCount_[sy * W + sx];
                    ++c.n;
                }
                clouds_.push_back(c);
                ++r.smokesBuilt;
                ++r.smokesUp;
            }
        }
    }
    // Portals go last, after this tick's walls, mines and other builds exist, so a robot never lands
    // on one. Destinations are free tiles: no wall, battery, robot, mine, turret, charger, tripwire, or
    // tile where a decoy is about to appear. Two robots porting in the same tick never share a tile,
    // because the first one is already standing on its tile when the second one draws.
    for (int i : jumpers) {
        Robot& r = robots_[i];
        auto ok = [&](int x, int y) {
            if (!tileFree(x, y)) return false;
            for (auto& p : pending_) if (p.x == x && p.y == y) return false;
            return true;
        };
        const int H = rules_.height;
        int dx = -1, dy = -1, target = -1;
        const int R = rules_.portalRange;
        if (R > 0) { // near an enemy: a random living enemy player first, then the others in turn
            std::vector<int> foes;
            for (size_t j = 0; j < players_; ++j)
                if ((int)j != i && robots_[j].alive) foes.push_back((int)j);
            const int nf = (int)foes.size();
            const int first = nf ? portalRng_.below(nf) : 0;
            for (int k = 0; k < nf && dx < 0; ++k) {
                target = foes[(first + k) % nf];
                const Robot& f = robots_[target];
                const int side = 2 * R + 1;
                for (int t = 0; t < 32 && dx < 0; ++t) {
                    const int x = f.x - R + portalRng_.below(side), y = f.y - R + portalRng_.below(side);
                    if (ok(x, y)) { dx = x; dy = y; }
                }
                if (dx < 0) { // crowded around this enemy: walk its whole square from a random start
                    const int start = portalRng_.below(side * side);
                    for (int q = 0; q < side * side && dx < 0; ++q) {
                        const int c = (start + q) % (side * side), x = f.x - R + c % side, y = f.y - R + c / side;
                        if (ok(x, y)) { dx = x; dy = y; }
                    }
                }
            }
        }
        for (int t = 0; t < 64 && dx < 0; ++t) { // anywhere (portal_range 0, or no room near any enemy)
            const int x = portalRng_.below(W), y = portalRng_.below(H);
            if (ok(x, y)) { dx = x; dy = y; }
        }
        if (dx < 0) { // crowded board: walk every tile from a random start
            const int start = portalRng_.below(W * H);
            for (int k = 0; k < W * H && dx < 0; ++k) {
                const int t = (start + k) % (W * H);
                if (ok(t % W, t / W)) { dx = t % W; dy = t / W; }
            }
        }
        if (dx < 0) continue; // nowhere to go: the build fails and costs nothing
        if (R > 0 && target >= 0 && std::abs(robots_[target].x - dx) <= R && std::abs(robots_[target].y - dy) <= R) {
            // Landed near its target: face it, along the longer axis (east/west on a tie).
            const int ex = robots_[target].x - dx, ey = robots_[target].y - dy;
            if (std::abs(ex) >= std::abs(ey)) r.dir = ex > 0 ? 1 : 3;
            else r.dir = ey > 0 ? 2 : 0;
        }
        ev_.portals.push_back({i, r.x, r.y, dx, dy});
        r.x = dx;
        r.y = dy;
        pos_[i].x = (int16_t)dx;
        pos_[i].y = (int16_t)dy;
        r.tx = dx;
        r.ty = dy;
        r.energy -= rules_.buildCost;
        r.ok = 1;
        ++r.portals;
    }
}

// Attacks that struck a built wall this tick. Every hit counts and walls fall only after all
// attacks are resolved, so the order robots are listed in never matters.
void Arena::breakWalls() {
    if (struck_.empty()) return;
    const int W = rules_.width;
    for (auto& h : struck_) --hp_[h.second];
    for (auto& h : struck_) {
        const int t = h.second;
        if (hp_[t] <= 0) ++robots_[side(h.first)].wallsBroken;
        bool seen = false;
        for (auto& w : ev_.wallHits) seen = seen || (w.first == t % W && w.second == t / W);
        if (!seen) ev_.wallHits.emplace_back(t % W, t / W);
    }
    for (auto& h : struck_) {
        const int t = h.second;
        if (hp_[t] > 0 || !wall_[t]) continue;
        wall_[t] = 0;
        hp_[t] = 0;
        if (owner_[t] >= 0) --robots_[owner_[t]].wallsUp;
        owner_[t] = -1;
        ev_.broken.emplace_back(t % W, t / W);
    }
}

std::vector<int> Arena::ranks() const {
    const int n = (int)players_; // clones never place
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
