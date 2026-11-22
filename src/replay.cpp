#include "replay.hpp"

namespace gb {
namespace {
std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c >= 32) o += c;
    }
    return o;
}
} // namespace

Replay::Replay(const Arena& a, const std::vector<std::string>& names, uint64_t seed) {
    const Rules& r = a.rules();
    header_ = "{\"w\":" + std::to_string(r.width) + ",\"h\":" + std::to_string(r.height) +
              ",\"seed\":" + std::to_string(seed) + ",\"maxEnergy\":" + std::to_string(r.maxEnergy) +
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

// Per robot: [x,y,dir,energy,alive,act,ok,tx,ty,defending]
std::string Replay::frame(const Arena& a, bool initial) {
    std::string s = "{\"r\":[";
    const auto& rs = a.robots();
    for (size_t i = 0; i < rs.size(); ++i) {
        const Robot& r = rs[i];
        if (i) s += ",";
        s += "[" + std::to_string(r.x) + "," + std::to_string(r.y) + "," + std::to_string(r.dir) + "," +
             std::to_string(r.energy) + "," + (r.alive ? "1" : "0") + "," +
             std::to_string(initial ? 0 : (int)r.act.kind) + "," + std::to_string(initial ? 0 : r.ok) + "," +
             std::to_string(r.tx) + "," + std::to_string(r.ty) + "," + (r.defending ? "1" : "0") + "]";
    }
    s += "]";
    if (!initial) {
        const TickEvents& e = a.events();
        if (!e.hits.empty()) {
            s += ",\"hit\":[";
            for (size_t i = 0; i < e.hits.size(); ++i) {
                if (i) s += ",";
                s += "[" + std::to_string(e.hits[i].attacker) + "," + std::to_string(e.hits[i].target) + "," +
                     (e.hits[i].landed ? "1" : "0") + "]";
            }
            s += "]";
        }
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
    std::string s = header_ + ",\"frames\":[";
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
