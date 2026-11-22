#include "score.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace gb {

std::vector<double> scoreBattle(const Arena& a, const ScoreWeights& w) {
    const int n = (int)a.robots().size();
    const std::vector<int> rk = a.ranks();
    std::vector<double> pts(n, 0.0);
    for (int i = 0; i < n; ++i) {
        const Robot& r = a.robots()[i];
        // placement, averaged over the places a tie spans
        int tied = 0;
        for (int j = 0; j < n; ++j) if (rk[j] == rk[i]) ++tied;
        double place = 0;
        for (int k = 0; k < tied; ++k) {
            int slot = rk[i] - 1 + k;
            place += slot < 4 ? w.place[slot] : 0.0;
        }
        pts[i] += place / tied;
        pts[i] += w.kill * r.kills;
        pts[i] += w.damage * r.damageDealt;
        pts[i] += w.refuel * std::min(r.refuels, w.refuelCap);
        pts[i] += w.survival * (r.alive ? a.tickCount() : r.deathTick);
        pts[i] += w.strike * std::min(r.strikes, w.strikeCap);
    }
    return pts;
}

namespace {

bool toInt(const std::string& v, int& out) {
    char* end = nullptr;
    long x = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str() || *end) return false;
    out = (int)x;
    return true;
}
bool toDouble(const std::string& v, double& out) {
    char* end = nullptr;
    double x = std::strtod(v.c_str(), &end);
    if (end == v.c_str() || *end) return false;
    out = x;
    return true;
}
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::string num(double d) {
    char b[32];
    std::snprintf(b, sizeof b, "%g", d);
    return b;
}

} // namespace

bool applySetting(EvolveSettings& s, const std::string& keyIn, const std::string& valueIn, std::string& err) {
    const std::string key = trim(keyIn), v = trim(valueIn);
    bool ok = true;
    int* ip = nullptr;
    double* dp = nullptr;

    if (key == "seed") {
        char* end = nullptr;
        s.seed = std::strtoull(v.c_str(), &end, 10);
        ok = end != v.c_str() && !*end;
    } else if (key == "w_place") {
        std::stringstream ss(v);
        std::string part;
        int i = 0;
        while (std::getline(ss, part, ',') && i < 4) ok = ok && toDouble(trim(part), s.weights.place[i++]);
        ok = ok && i == 4;
    }
    else if (key == "rounds") ip = &s.rounds;
    else if (key == "threads") ip = &s.threads;
    else if (key == "margin") dp = &s.margin;
    else if (key == "confidence") dp = &s.confidence;
    else if (key == "outsider") { s.outsider = v; ok = !v.empty(); }
    else if (key == "outsider_rounds") ip = &s.outsiderRounds;
    else if (key == "outsider_weight") dp = &s.outsiderWeight;
    else if (key == "confirm_rounds") ip = &s.confirmRounds;
    else if (key == "confirm_confidence") dp = &s.confirmConfidence;
    else if (key == "prune_every") ip = &s.pruneEvery;
    else if (key == "prune_rounds") ip = &s.pruneRounds;
    else if (key == "bench_every") ip = &s.benchEvery;
    else if (key == "bench_rounds") ip = &s.benchRounds;
    else if (key == "replay_every") ip = &s.replayEvery;
    else if (key == "w_kill") dp = &s.weights.kill;
    else if (key == "w_damage") dp = &s.weights.damage;
    else if (key == "w_refuel") dp = &s.weights.refuel;
    else if (key == "refuel_cap") ip = &s.weights.refuelCap;
    else if (key == "w_survival") dp = &s.weights.survival;
    else if (key == "w_strike") dp = &s.weights.strike;
    else if (key == "strike_cap") ip = &s.weights.strikeCap;
    else if (key == "max_statements") ip = &s.limits.maxStatements;
    else if (key == "max_depth") ip = &s.limits.maxDepth;
    else if (key == "attack_damage") ip = &s.rules.attackDamage;
    else if (key == "attack_range") ip = &s.rules.attackRange;
    else if (key == "scan_range") ip = &s.rules.scanRange;
    else if (key == "budget") ip = &s.rules.vmBudget;
    else if (key == "batteries") ip = &s.rules.batteries;
    else if (key == "start_energy") ip = &s.rules.startEnergy;
    else if (key == "max_energy") ip = &s.rules.maxEnergy;
    else if (key == "map") {
        if (v == "open" || v == "0") s.rules.map = MAP_OPEN;
        else if (v == "maze" || v == "1") s.rules.map = MAP_MAZE;
        else ok = false;
    }
    else if (key == "wall_density") ip = &s.rules.wallDensity;
    else if (key == "map_seed") {
        char* end = nullptr;
        s.rules.mapSeed = std::strtoull(v.c_str(), &end, 10);
        ok = end != v.c_str() && !*end;
    }
    else { err = "unknown setting '" + key + "'"; return false; }

    if (ip) ok = toInt(v, *ip);
    if (dp) ok = toDouble(v, *dp);
    if (ok && key == "wall_density") ok = s.rules.wallDensity >= 0 && s.rules.wallDensity <= 35;
    if (ok && key == "outsider_weight") ok = s.outsiderWeight >= 0 && s.outsiderWeight <= 1;
    if (!ok) { err = "bad value '" + v + "' for " + key; return false; }
    return true;
}

bool loadSettingsFile(const std::string& path, EvolveSettings& s, std::string& err) {
    std::ifstream f(path);
    if (!f) { err = "cannot read " + path; return false; }
    std::string line;
    int n = 0;
    while (std::getline(f, line)) {
        ++n;
        size_t hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        if (trim(line).empty()) continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) { err = path + ":" + std::to_string(n) + ": expected key = value"; return false; }
        if (!applySetting(s, line.substr(0, eq), line.substr(eq + 1), err)) {
            err = path + ":" + std::to_string(n) + ": " + err;
            return false;
        }
    }
    return true;
}

std::string settingsText(const EvolveSettings& s) {
    const ScoreWeights& w = s.weights;
    std::string o;
    o += "# GridBots evolution settings\n";
    o += "seed = " + std::to_string(s.seed) + "\n";
    o += "rounds = " + std::to_string(s.rounds) + "\n";
    o += "threads = " + std::to_string(s.threads) + "\n";
    o += "margin = " + num(s.margin) + "\n";
    o += "confidence = " + num(s.confidence) + "\n";
    o += "outsider = " + s.outsider + "\n";
    o += "outsider_rounds = " + std::to_string(s.outsiderRounds) + "\n";
    o += "outsider_weight = " + num(s.outsiderWeight) + "\n";
    o += "confirm_rounds = " + std::to_string(s.confirmRounds) + "\n";
    o += "confirm_confidence = " + num(s.confirmConfidence) + "\n";
    o += "prune_every = " + std::to_string(s.pruneEvery) + "\n";
    o += "prune_rounds = " + std::to_string(s.pruneRounds) + "\n";
    o += "bench_every = " + std::to_string(s.benchEvery) + "\n";
    o += "bench_rounds = " + std::to_string(s.benchRounds) + "\n";
    o += "replay_every = " + std::to_string(s.replayEvery) + "\n";
    o += "\n# scoring\n";
    o += "w_place = " + num(w.place[0]) + "," + num(w.place[1]) + "," + num(w.place[2]) + "," + num(w.place[3]) + "\n";
    o += "w_kill = " + num(w.kill) + "\n";
    o += "w_damage = " + num(w.damage) + "\n";
    o += "w_refuel = " + num(w.refuel) + "\n";
    o += "refuel_cap = " + std::to_string(w.refuelCap) + "\n";
    o += "w_survival = " + num(w.survival) + "\n";
    o += "w_strike = " + num(w.strike) + "\n";
    o += "strike_cap = " + std::to_string(w.strikeCap) + "\n";
    o += "\n# mutation limits\n";
    o += "max_statements = " + std::to_string(s.limits.maxStatements) + "\n";
    o += "max_depth = " + std::to_string(s.limits.maxDepth) + "\n";
    o += "\n# arena rules\n";
    o += "attack_damage = " + std::to_string(s.rules.attackDamage) + "\n";
    o += "attack_range = " + std::to_string(s.rules.attackRange) + "\n";
    o += "scan_range = " + std::to_string(s.rules.scanRange) + "\n";
    o += "budget = " + std::to_string(s.rules.vmBudget) + "\n";
    o += "batteries = " + std::to_string(s.rules.batteries) + "\n";
    o += "start_energy = " + std::to_string(s.rules.startEnergy) + "\n";
    o += "max_energy = " + std::to_string(s.rules.maxEnergy) + "\n";
    o += "\n# map: open, or maze (seed-generated walls)\n";
    o += std::string("map = ") + (s.rules.map == MAP_MAZE ? "maze" : "open") + "\n";
    o += "wall_density = " + std::to_string(s.rules.wallDensity) + "\n";
    o += "map_seed = " + std::to_string(s.rules.mapSeed) + "\n";
    return o;
}

const char* settingsHelp() {
    return "  seed rounds threads margin confidence bench_every bench_rounds replay_every\n"
           "  outsider outsider_rounds outsider_weight confirm_rounds confirm_confidence\n"
           "  prune_every prune_rounds\n"
           "  w_place (4 numbers, comma separated) w_kill w_damage w_refuel refuel_cap\n"
           "  w_survival w_strike strike_cap max_statements max_depth\n"
           "  attack_damage attack_range scan_range budget batteries start_energy max_energy\n"
           "  map (open or maze) wall_density (0-35) map_seed (0 = new maze every battle)\n";
}

} // namespace gb
