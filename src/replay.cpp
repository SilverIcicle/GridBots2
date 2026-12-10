#include "replay.hpp"

#include <algorithm>

namespace gb {
namespace {
std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '<') o += "\\u003c";
        else if ((unsigned char)c >= 32) o += c;
    }
    return o;
}
} // namespace

Replay::Replay(const Arena& a, const std::vector<std::string>& names, uint64_t seed) {
    const Rules& r = a.rules();
    header_ = "{\"w\":" + std::to_string(r.width) + ",\"h\":" + std::to_string(r.height) +
              ",\"seed\":" + std::to_string(seed) + ",\"maxEnergy\":" + std::to_string(r.maxEnergy) +
              (r.buildCost > 0 ? ",\"wallHits\":" + std::to_string(std::max(1, r.wallHits)) +
                                    ",\"chargeAmount\":" + std::to_string(std::max(1, r.chargeAmount)) +
                                    ",\"chargeRange\":" + std::to_string(r.chargeRange) +
                                    ",\"startEnergy\":" + std::to_string(std::max(1, r.startEnergy))
                              : std::string()) +
              ",\"names\":[";
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) header_ += ",";
        header_ += "\"" + esc(names[i]) + "\"";
    }
    header_ += "],\"batteries\":[";
    auto b = a.batteryList();
    for (size_t i = 0; i < b.size(); ++i) {
        if (i) header_ += ",";
        header_ += "[" + std::to_string(b[i].first) + "," + std::to_string(b[i].second) + "]";
    }
    header_ += "]";
    if (a.hasWalls()) {
        header_ += ",\"walls\":[";
        auto w = a.wallList();
        for (size_t i = 0; i < w.size(); ++i) {
            if (i) header_ += ",";
            header_ += "[" + std::to_string(w[i].first) + "," + std::to_string(w[i].second) + "]";
        }
        header_ += "]";
    }
    frames_.push_back(frame(a, true));
}

// Per robot: [x,y,dir,energy,alive,act,ok,tx,ty,defending,shielded,snared]
std::string Replay::frame(const Arena& a, bool initial) {
    std::string s = "{\"r\":[";
    const auto& rs = a.robots();
    for (size_t i = 0; i < rs.size(); ++i) {
        const Robot& r = rs[i];
        if (i) s += ",";
        s += "[" + std::to_string(r.x) + "," + std::to_string(r.y) + "," + std::to_string(r.dir) + "," +
             std::to_string(r.energy) + "," + (r.alive ? "1" : "0") + "," +
             std::to_string(initial ? 0 : (int)r.act.kind) + "," + std::to_string(initial ? 0 : r.ok) + "," +
             std::to_string(r.tx) + "," + std::to_string(r.ty) + "," + (r.defending ? "1" : "0") + "," +
             (r.shieldTicks > 0 ? "1" : "0") + "," + (r.snared > 0 ? "1" : "0") + "]";
    }
    s += "]";
    if (!initial) {
        const TickEvents& e = a.events();
        if (!e.hits.empty()) {
            s += ",\"hit\":[";
            for (size_t i = 0; i < e.hits.size(); ++i) {
                if (i) s += ",";
                s += "[" + std::to_string(e.hits[i].attacker) + "," + std::to_string(e.hits[i].target) + "," +
                     (e.hits[i].landed ? "1" : "0") + "," + std::to_string(e.hits[i].tx) + "," +
                     std::to_string(e.hits[i].ty) + "]"; // [attacker, target, landed, x, y]
            }
            s += "]";
        }
        // building: walls built, built walls struck, and built walls destroyed this tick
        auto tiles = [&](const char* key, const std::vector<std::pair<int, int>>& v) {
            if (v.empty()) return;
            s += ",\"" + std::string(key) + "\":[";
            for (size_t i = 0; i < v.size(); ++i) {
                if (i) s += ",";
                s += "[" + std::to_string(v[i].first) + "," + std::to_string(v[i].second) + "]";
            }
            s += "]";
        };
        tiles("build", e.built);
        tiles("wallhit", e.wallHits);
        tiles("broke", e.broken);
        // mines and turrets: [x,y,owner] placed, [x,y] clicked, [x,y,victim,landed] went off,
        // [x,y,target,landed] turret shots, [x,y] turrets removed
        auto rows = [&](const char* key, const std::vector<std::vector<int>>& v) {
            if (v.empty()) return;
            s += ",\"" + std::string(key) + "\":[";
            for (size_t i = 0; i < v.size(); ++i) {
                if (i) s += ",";
                s += "[";
                for (size_t j = 0; j < v[i].size(); ++j) s += (j ? "," : "") + std::to_string(v[i][j]);
                s += "]";
            }
            s += "]";
        };
        std::vector<std::vector<int>> mines, blasts, turrets, shots;
        for (auto& m : e.mines) mines.push_back({m.x, m.y, m.owner});
        for (auto& b : e.blasts) blasts.push_back({b.x, b.y, b.victim, b.landed ? 1 : 0});
        for (auto& t : e.turrets) turrets.push_back({t.x, t.y, t.owner});
        for (auto& h : e.shots) shots.push_back({h.x, h.y, h.target, h.landed ? 1 : 0, h.tx, h.ty});
        rows("mine", mines);
        tiles("click", e.clicks);
        rows("blast", blasts);
        rows("turret", turrets);
        rows("shot", shots);
        tiles("tgone", e.turretsGone);
        // decoys, chargers, tripwires and smoke: a full snapshot every frame they exist
        std::vector<std::vector<int>> dec, chg, trw, smk;
        // decoy clones, in robot order after the players, so a hit or shot whose target index is
        // past the players names dec[target - players]: [x,y,owner,dir,energy,action,ok,tx,ty]
        for (auto& d : a.clones())
            dec.push_back({d.x, d.y, d.owner, d.dir, d.energy, (int)d.act.kind, d.ok, d.tx, d.ty});
        for (auto& c : a.chargers()) chg.push_back({c.x, c.y, c.owner, c.left});
        if (a.hasTripwires())
            for (int y = 0; y < a.rules().height; ++y)
                for (int x = 0; x < a.rules().width; ++x)
                    if (a.tripAt(x, y) >= 0) trw.push_back({x, y, a.tripAt(x, y)});
        for (auto& c : a.clouds())
            for (int i = 0; i < c.n; ++i) smk.push_back({c.x[i], c.y[i], c.owner});
        rows("dec", dec);
        rows("chg", chg);
        rows("trw", trw);
        rows("smk", smk);
        tiles("trip", e.tripped);
        std::vector<std::vector<int>> port; // portals: [robot, from x, from y, to x, to y]
        for (auto& j : e.portals) port.push_back({j.bot, j.fx, j.fy, j.tx, j.ty});
        rows("port", port);
        std::vector<std::vector<int>> sw, snr, bmb, bbl, hrv;
        for (auto& w : e.shockwaves) sw.push_back({w.bot, w.x, w.y, w.range});
        if (a.hasSnares())
            for (int y = 0; y < a.rules().height; ++y)
                for (int x = 0; x < a.rules().width; ++x)
                    if (a.snareAt(x, y) >= 0) snr.push_back({x, y, a.snareAt(x, y)});
        for (auto& b : a.bombs()) bmb.push_back({b.x, b.y, b.owner, std::max(0, a.rules().bombFuse - (a.tickCount() - b.placed))});
        for (auto& b : e.bombBlasts) bbl.push_back({b.x, b.y, b.owner, b.range});
        for (auto& h : a.harvesters()) hrv.push_back({h.x, h.y, h.owner, h.left});
        rows("sw", sw);
        rows("snr", snr);
        tiles("snrd", e.snared);
        rows("bmb", bmb);
        rows("bbl", bbl);
        rows("hrv", hrv);
        if (!e.pickups.empty()) {
            s += ",\"pick\":[";
            for (size_t i = 0; i < e.pickups.size(); ++i) {
                if (i) s += ",";
                s += "[" + std::to_string(e.pickups[i].first) + "," + std::to_string(e.pickups[i].second) + "]";
            }
            s += "]";
        }
    }
    s += "}";
    return s;
}

void Replay::capture(const Arena& a) { frames_.push_back(frame(a, false)); }

std::string Replay::json(const Arena& fin) const {
    size_t total = header_.size() + 128;
    for (const auto& f : frames_) total += f.size() + 1;
    std::string s;
    s.reserve(total);
    s += header_;
    s += ",\"frames\":[";
    for (size_t i = 0; i < frames_.size(); ++i) {
        if (i) s += ",";
        s += frames_[i];
    }
    s += "],\"result\":{\"ticks\":" + std::to_string(fin.tickCount()) + ",\"ranks\":[";
    auto rk = fin.ranks();
    for (size_t i = 0; i < rk.size(); ++i) { if (i) s += ","; s += std::to_string(rk[i]); }
    s += "],\"kills\":[";
    for (size_t i = 0; i < fin.robots().size(); ++i) { if (i) s += ","; s += std::to_string(fin.robots()[i].kills); }
    s += "]}}";
    return s;
}

} // namespace gb
