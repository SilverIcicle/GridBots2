#include "score.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace gb {

const char* const kBuildNames[13] = {
    "wall", "mine", "turret", "decoy", "charger", "tripwire", "smoke", "portal",
    "shockwave", "snare", "bomb", "harvester", "shield"};
constexpr int kBuildCount = (int)(sizeof(kBuildNames) / sizeof(kBuildNames[0]));

// "mine, Turret,wall" -> {"wall", "mine", "turret"} (fixed order). "none" (when allowed) -> {}.
static bool parseBuildList(const std::string& v, std::vector<std::string>& out, bool allowNone) {
    std::vector<std::string> want;
    std::string cur;
    for (char c : v + ",") {
        if (c == ',') {
            size_t a = cur.find_first_not_of(" \t"), b = cur.find_last_not_of(" \t");
            cur = a == std::string::npos ? "" : cur.substr(a, b - a + 1);
            for (auto& ch : cur) ch = (char)std::tolower((unsigned char)ch);
            if (cur == "harvestor") cur = "harvester";
            if (!cur.empty()) want.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.clear();
    if (allowNone && want.size() == 1 && want[0] == "none") return true;
    for (auto& w : want) {
        bool known = false;
        for (auto* t : kBuildNames) known = known || w == t;
        if (!known) return false;
    }
    for (auto* t : kBuildNames)
        for (auto& w : want)
            if (w == t) { out.push_back(t); break; }
    return true;
}

std::string buildListText(int mask) {
    std::string t;
    for (int b = 0; b < kBuildCount; ++b)
        if (mask & (1 << b)) t += (t.empty() ? "" : ", ") + std::string(kBuildNames[b]);
    return t.empty() ? "none" : t;
}

std::vector<double> scoreBattle(const Arena& a, const ScoreWeights& w, const std::vector<int>& rk) {
    const int n = (int)a.robots().size();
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

std::vector<double> scoreBattle(const Arena& a, const ScoreWeights& w) {
    return scoreBattle(a, w, a.ranks());
}

namespace {

bool toInt(const std::string& v, int& out) {
    errno = 0;
    char* end = nullptr;
    long long x = std::strtoll(v.c_str(), &end, 10);
    if (end == v.c_str() || *end || errno == ERANGE || x < INT_MIN || x > INT_MAX) return false;
    out = (int)x;
    return true;
}
bool toUInt64(const std::string& v, uint64_t& out) {
    if (v.empty() || v[0] == '-') return false;
    errno = 0;
    char* end = nullptr;
    unsigned long long x = std::strtoull(v.c_str(), &end, 10);
    if (end == v.c_str() || *end || errno == ERANGE) return false;
    out = (uint64_t)x;
    return true;
}
bool toDouble(const std::string& v, double& out) {
    errno = 0;
    char* end = nullptr;
    double x = std::strtod(v.c_str(), &end);
    if (end == v.c_str() || *end || errno == ERANGE || !std::isfinite(x)) return false;
    out = x;
    return true;
}
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::string num(double d) {
    char b[48];
    std::snprintf(b, sizeof b, "%.15g", d);
    return b;
}

} // namespace

bool applySetting(EvolveSettings& dst, const std::string& keyIn, const std::string& valueIn, std::string& err) {
    EvolveSettings s = dst;
    const std::string key = trim(keyIn), v = trim(valueIn);
    bool ok = true;
    int* ip = nullptr;
    double* dp = nullptr;

    if (key == "seed") {
        ok = toUInt64(v, s.seed);
    } else if (key == "w_place") {
        std::stringstream ss(v);
        std::string part;
        int i = 0;
        while (std::getline(ss, part, ',')) {
            if (i >= 4) { ok = false; break; }
            ok = ok && toDouble(trim(part), s.weights.place[i++]);
        }
        ok = ok && i == 4 && (!v.empty() && v.back() != ',');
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
    else if (key == "neutral_rounds") ip = &s.neutralRounds;
    else if (key == "neutral_retries") ip = &s.neutralRetries;
    else if (key == "holdout") { s.holdout = v; }
    else if (key == "holdout_every") ip = &s.holdoutEvery;
    else if (key == "holdout_rounds") ip = &s.holdoutRounds;
    else if (key == "archive_every") ip = &s.archiveEvery;
    else if (key == "archive_size") ip = &s.archiveSize;
    else if (key == "history_every") ip = &s.historyEvery;
    else if (key == "history_rounds") ip = &s.historyRounds;
    else if (key == "outsider_past") ip = &s.outsiderPast;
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
    else if (key == "build_cost") ip = &s.rules.buildCost;
    else if (key == "build_max") ip = &s.rules.buildMax;
    else if (key == "wall_hits") ip = &s.rules.wallHits;
    else if (key == "mine_max") ip = &s.rules.mineMax;
    else if (key == "decoy_max") ip = &s.rules.decoyMax;
    else if (key == "decoy_energy") ip = &s.rules.decoyEnergy;
    else if (key == "charge_range") ip = &s.rules.chargeRange;
    else if (key == "charger_total") ip = &s.rules.chargerTotal;
    else if (key == "charge_amount") ip = &s.rules.chargeAmount;
    else if (key == "charge_rate") ip = &s.rules.chargeRate;
    else if (key == "trip_max") ip = &s.rules.tripMax;
    else if (key == "smoke_max") ip = &s.rules.smokeMax;
    else if (key == "smoke_ticks") ip = &s.rules.smokeTicks;
    else if (key == "portal_max") ip = &s.rules.portalMax;
    else if (key == "portal_range") ip = &s.rules.portalRange;
    else if (key == "shockwave_max") ip = &s.rules.shockwaveMax;
    else if (key == "shockwave_range") ip = &s.rules.shockwaveRange;
    else if (key == "snare_max") ip = &s.rules.snareMax;
    else if (key == "snare_ticks") ip = &s.rules.snareTicks;
    else if (key == "bomb_max") ip = &s.rules.bombMax;
    else if (key == "bomb_fuse") ip = &s.rules.bombFuse;
    else if (key == "bomb_range") ip = &s.rules.bombRange;
    else if (key == "harvester_total") ip = &s.rules.harvesterTotal;
    else if (key == "harvester_rate") ip = &s.rules.harvesterRate;
    else if (key == "shield_ticks") ip = &s.rules.shieldTicks;
    else if (key == "build_types" || key == "build_allowed") { // comma separated; stored in a fixed order
        std::vector<std::string> out;
        std::string lv = v;
        for (auto& ch : lv) ch = (char)std::tolower((unsigned char)ch);
        const size_t la = lv.find_first_not_of(" \t"), lb = lv.find_last_not_of(" \t");
        lv = la == std::string::npos ? "" : lv.substr(la, lb - la + 1);
        if (key == "build_types" && lv == "auto") {
            s.limits.buildTypes.clear(); // follow build_allowed
        } else {
            ok = parseBuildList(v, out, key == "build_allowed");
            if (ok && key == "build_types") ok = !out.empty();
            if (ok && key == "build_types") s.limits.buildTypes = out;
        }
        if (ok && key == "build_allowed") {
            s.rules.buildAllowed = 0;
            for (int b = 0; b < kBuildCount; ++b)
                for (auto& t : out) if (t == kBuildNames[b]) s.rules.buildAllowed |= 1 << b;
        }
    }
    else if (key == "map_seed") {
        ok = toUInt64(v, s.rules.mapSeed);
    }
    else { err = "unknown setting '" + key + "'"; return false; }

    if (ip) ok = toInt(v, *ip);
    if (dp) ok = toDouble(v, *dp);
    if (ok && key == "rounds") ok = s.rounds >= 1;
    if (ok && key == "threads") ok = s.threads >= 0;
    if (ok && key == "outsider_rounds") ok = s.outsiderRounds >= 0;
    if (ok && key == "confirm_rounds") ok = s.confirmRounds >= 0;
    if (ok && key == "neutral_rounds") ok = s.neutralRounds >= 0;
    if (ok && key == "neutral_retries") ok = s.neutralRetries >= 0;
    if (ok && key == "holdout_every") ok = s.holdoutEvery >= 0;
    if (ok && key == "holdout_rounds") ok = s.holdoutRounds >= 0;
    if (ok && key == "archive_every") ok = s.archiveEvery >= 0;
    if (ok && key == "history_every") ok = s.historyEvery >= 0;
    if (ok && key == "history_rounds") ok = s.historyRounds >= 0;
    if (ok && key == "prune_every") ok = s.pruneEvery >= 0;
    if (ok && key == "prune_rounds") ok = s.pruneRounds >= 0;
    if (ok && key == "bench_every") ok = s.benchEvery >= 0;
    if (ok && key == "bench_rounds") ok = s.benchRounds >= 0;
    if (ok && key == "replay_every") ok = s.replayEvery >= 0;
    if (ok && key == "refuel_cap") ok = s.weights.refuelCap >= 0;
    if (ok && key == "strike_cap") ok = s.weights.strikeCap >= 0;
    if (ok && key == "max_statements") ok = s.limits.maxStatements >= 1;
    if (ok && key == "max_depth") ok = s.limits.maxDepth >= 1;
    if (ok && key == "attack_damage") ok = s.rules.attackDamage >= 0;
    if (ok && key == "attack_range") ok = s.rules.attackRange >= 1;
    if (ok && key == "scan_range") ok = s.rules.scanRange >= 1;
    if (ok && key == "budget") ok = s.rules.vmBudget >= 1;
    if (ok && key == "batteries") ok = s.rules.batteries >= 0 && s.rules.batteries <= 1500;
    if (ok && key == "start_energy") ok = s.rules.startEnergy >= 1;
    if (ok && key == "max_energy") ok = s.rules.maxEnergy >= 1;
    if (ok && key == "wall_density") ok = s.rules.wallDensity >= 0 && s.rules.wallDensity <= 35;
    if (ok && key == "build_cost") ok = s.rules.buildCost >= 0;
    if (ok && key == "build_max") ok = s.rules.buildMax >= 1;
    if (ok && key == "wall_hits") ok = s.rules.wallHits >= 1;
    if (ok && key == "mine_max") ok = s.rules.mineMax >= 1;
    if (ok && (key == "decoy_max" || key == "trip_max" || key == "smoke_max" || key == "charge_rate"))
        ok = (key == "decoy_max" ? s.rules.decoyMax : key == "trip_max" ? s.rules.tripMax
              : key == "smoke_max" ? s.rules.smokeMax : s.rules.chargeRate) >= 1;
    if (ok && key == "charger_total") ok = s.rules.chargerTotal >= 0;
    if (ok && key == "decoy_energy") ok = s.rules.decoyEnergy >= 1;
    if (ok && key == "charge_range") ok = s.rules.chargeRange >= 0 && s.rules.chargeRange <= 10;
    if (ok && key == "charge_amount") ok = s.rules.chargeAmount >= 1;
    if (ok && key == "smoke_ticks") ok = s.rules.smokeTicks >= 1;
    if (ok && key == "portal_max") ok = s.rules.portalMax >= 1;
    if (ok && key == "portal_range") ok = s.rules.portalRange >= 0 && s.rules.portalRange <= 20;
    if (ok && key == "shockwave_max") ok = s.rules.shockwaveMax >= 1;
    if (ok && key == "shockwave_range") ok = s.rules.shockwaveRange >= 1 && s.rules.shockwaveRange <= 10;
    if (ok && key == "snare_max") ok = s.rules.snareMax >= 1;
    if (ok && key == "snare_ticks") ok = s.rules.snareTicks >= 1;
    if (ok && key == "bomb_max") ok = s.rules.bombMax >= 1;
    if (ok && key == "bomb_fuse") ok = s.rules.bombFuse >= 1;
    if (ok && key == "bomb_range") ok = s.rules.bombRange >= 1 && s.rules.bombRange <= 5;
    if (ok && key == "harvester_total") ok = s.rules.harvesterTotal >= 0;
    if (ok && key == "harvester_rate") ok = s.rules.harvesterRate >= 1;
    if (ok && key == "shield_ticks") ok = s.rules.shieldTicks >= 1;
    if (ok && key == "outsider_past") ok = s.outsiderPast >= 0 && s.outsiderPast <= 3;
    if (ok && key == "archive_size") ok = s.archiveSize >= 2;
    if (ok && key == "outsider_weight") ok = s.outsiderWeight >= 0 && s.outsiderWeight <= 1;
    if (!ok) { err = "bad value '" + v + "' for " + key; return false; }
    dst = std::move(s);
    return true;
}

bool loadSettingsFile(const std::string& path, EvolveSettings& s, std::string& err) {
    std::ifstream f(path);
    if (!f) { err = "cannot read " + path; return false; }
    std::string line;
    int n = 0;
    while (std::getline(f, line)) {
        ++n;
        const std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) { err = path + ":" + std::to_string(n) + ": expected key = value"; return false; }
        const std::string key = trim(line.substr(0, eq));
        std::string val = line.substr(eq + 1);
        // Strip inline '# comment' except inside file-path bot lists where '#' may appear in paths.
        if (key != "outsider" && key != "holdout") {
            size_t hash = val.find('#');
            if (hash != std::string::npos) val = val.substr(0, hash);
        }
        if (!applySetting(s, key, val, err)) {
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
    o += "outsider_past = " + std::to_string(s.outsiderPast) + "\n";
    o += "neutral_rounds = " + std::to_string(s.neutralRounds) + "\n";
    o += "neutral_retries = " + std::to_string(s.neutralRetries) + "\n";
    o += "holdout = " + s.holdout + "\n";
    o += "holdout_every = " + std::to_string(s.holdoutEvery) + "\n";
    o += "holdout_rounds = " + std::to_string(s.holdoutRounds) + "\n";
    o += "archive_every = " + std::to_string(s.archiveEvery) + "\n";
    o += "archive_size = " + std::to_string(s.archiveSize) + "\n";
    o += "history_every = " + std::to_string(s.historyEvery) + "\n";
    o += "history_rounds = " + std::to_string(s.historyRounds) + "\n";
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
    o += "\n# building: 'build <type>' costs build_cost energy (0 = building off)\n";
    o += "build_cost = " + std::to_string(s.rules.buildCost) + "\n";
    o += "build_max = " + std::to_string(s.rules.buildMax) + "\n";
    o += "wall_hits = " + std::to_string(s.rules.wallHits) + "\n";
    o += "mine_max = " + std::to_string(s.rules.mineMax) + "\n";
    o += "decoy_max = " + std::to_string(s.rules.decoyMax) + "\n";
    o += "decoy_energy = " + std::to_string(s.rules.decoyEnergy) + "\n";
    o += "charger_total = " + std::to_string(s.rules.chargerTotal) + "\n";
    o += "charge_amount = " + std::to_string(s.rules.chargeAmount) + "\n";
    o += "charge_rate = " + std::to_string(s.rules.chargeRate) + "\n";
    o += "charge_range = " + std::to_string(s.rules.chargeRange) + "\n";
    o += "trip_max = " + std::to_string(s.rules.tripMax) + "\n";
    o += "smoke_max = " + std::to_string(s.rules.smokeMax) + "\n";
    o += "smoke_ticks = " + std::to_string(s.rules.smokeTicks) + "\n";
    // Written only when it can matter, so runs saved before portals existed keep their fingerprint.
    // For the same reason the comment lines here never change (the fingerprint hashes them too);
    // portal is a valid type in both lists below even though the comment does not name it.
    if ((s.rules.buildAllowed & (1 << 7)) || s.rules.portalMax != 4 || s.rules.portalRange != 2) {
        o += "portal_max = " + std::to_string(s.rules.portalMax) + "\n";
        o += "portal_range = " + std::to_string(s.rules.portalRange) + "\n";
    }
    if ((s.rules.buildAllowed & (1 << 8)) || s.rules.shockwaveMax != 8 || s.rules.shockwaveRange != 2) {
        o += "shockwave_max = " + std::to_string(s.rules.shockwaveMax) + "\n";
        o += "shockwave_range = " + std::to_string(s.rules.shockwaveRange) + "\n";
    }
    if ((s.rules.buildAllowed & (1 << 9)) || s.rules.snareMax != 4 || s.rules.snareTicks != 3) {
        o += "snare_max = " + std::to_string(s.rules.snareMax) + "\n";
        o += "snare_ticks = " + std::to_string(s.rules.snareTicks) + "\n";
    }
    if ((s.rules.buildAllowed & (1 << 10)) || s.rules.bombMax != 2 || s.rules.bombFuse != 3 || s.rules.bombRange != 1) {
        o += "bomb_max = " + std::to_string(s.rules.bombMax) + "\n";
        o += "bomb_fuse = " + std::to_string(s.rules.bombFuse) + "\n";
        o += "bomb_range = " + std::to_string(s.rules.bombRange) + "\n";
    }
    if ((s.rules.buildAllowed & (1 << 11)) || s.rules.harvesterTotal != 1 || s.rules.harvesterRate != 4) {
        o += "harvester_total = " + std::to_string(s.rules.harvesterTotal) + "\n";
        o += "harvester_rate = " + std::to_string(s.rules.harvesterRate) + "\n";
    }
    if ((s.rules.buildAllowed & (1 << 12)) || s.rules.shieldTicks != 10) {
        o += "shield_ticks = " + std::to_string(s.rules.shieldTicks) + "\n";
    }
    {
        std::string t;
        for (auto& x : s.limits.buildTypes) t += (t.empty() ? "" : ", ") + x;
        if (t.empty()) t = "auto";
        o += "# types mutation may write: auto (= build_allowed) or a list of wall mine turret decoy charger tripwire smoke\n";
        o += "build_types = " + t + "\n";
        o += "# types that may be built in battles at all (scripts included); none = no building\n";
        o += "build_allowed = " + buildListText(s.rules.buildAllowed) + "\n";
    }
    return o;
}

const char* settingsHelp() {
    return "  seed rounds threads margin confidence bench_every bench_rounds replay_every\n"
           "  outsider outsider_rounds outsider_weight confirm_rounds confirm_confidence\n"
           "  prune_every prune_rounds outsider_past (0-3 archived champions per gauntlet round)\n"
           "  neutral_rounds neutral_retries holdout holdout_every holdout_rounds\n"
           "  archive_every archive_size (2+) history_every history_rounds\n"
           "  w_place (4 numbers, comma separated) w_kill w_damage w_refuel refuel_cap\n"
           "  w_survival w_strike strike_cap max_statements max_depth\n"
           "  attack_damage attack_range scan_range budget batteries start_energy max_energy\n"
           "  map (open or maze) wall_density (0-35) map_seed (0 = new maze every battle)\n"
           "  build_cost (0 = building off) build_max (walls per robot) wall_hits (hits to break one)\n"
           "  mine_max (mines per robot at once) decoy_max charger_total charge_amount charge_rate\n"
           "  trip_max smoke_max smoke_ticks build_types (types mutation may write, comma separated)\n"
           "  decoy_energy charge_range portal_max (teleports per robot per battle)\n"
           "  portal_range (0 = land anywhere, N = within N tiles of a random enemy, up to 20)\n"
           "  shockwave_max (8/battle) shockwave_range (2) snare_max snare_ticks\n"
           "  bomb_max bomb_fuse bomb_range harvester_total (1/battle) harvester_rate shield_ticks\n"
           "  build_allowed (types allowed in battles, comma separated, or none)\n";
}

MutateLimits mutateLimitsFor(const EvolveSettings& s) {
    MutateLimits lim = s.limits;
    lim.build = s.rules.buildCost > 0;
    std::vector<std::string> keep;
    if (lim.buildTypes.empty()) // auto: whatever build_allowed lets scripts build
        for (int b = 0; b < kBuildCount; ++b)
            if (s.rules.buildAllowed & (1 << b)) keep.push_back(kBuildNames[b]);
    for (auto& t : lim.buildTypes)
        for (int b = 0; b < kBuildCount; ++b)
            if (t == kBuildNames[b] && (s.rules.buildAllowed & (1 << b))) keep.push_back(t);
    if (keep.empty()) lim.build = false;
    else lim.buildTypes = keep;
    return lim;
}

} // namespace gb
