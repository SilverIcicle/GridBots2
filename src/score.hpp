// Battle scoring (fitness) and the shared key = value settings format.
#pragma once
#include "arena.hpp"
#include "mutate.hpp"

#include <algorithm>
#include <string>
#include <thread>
#include <vector>

namespace gb {

extern const char* const kBuildNames[13]; // build types in bit order: wall..portal, shockwave snare bomb harvester shield
std::string buildListText(int mask);    // "wall, mine" or "none"
struct EvolveSettings;
// Mutation limits for a run: building on when build_cost > 0, and only build_types that
// build_allowed permits (building off for mutation when none are left).
MutateLimits mutateLimitsFor(const EvolveSettings& s);

// Default worker count: half the hardware threads (more threads measured slower).
inline int defaultThreads() {
    return std::max(1, (int)std::thread::hardware_concurrency() / 2);
}

// Defaults: placement, kills and damage drive evolution; refuels and survival
// are small shaping terms so bots do not evolve into passive turtles.
struct ScoreWeights {
    double place[4] = {5, 3, 1, 0}; // 1st..4th, split evenly between tied robots
    double kill = 2.0;              // per kill
    double damage = 0.01;           // per point of damage dealt (+1.0 per 100-damage hit)
    double refuel = 0.5;            // per refuel, up to refuelCap
    int refuelCap = 4;
    double survival = 0.001;        // per tick survived
    double strike = -0.05;          // per monitor strike, up to strikeCap
    int strikeCap = 50;
};

std::vector<double> scoreBattle(const Arena& a, const ScoreWeights& w);
std::vector<double> scoreBattle(const Arena& a, const ScoreWeights& w, const std::vector<int>& rk);

struct EvolveSettings {
    EvolveSettings() { rules.buildCost = 20; } // evolution runs build by default; plain battles keep Rules' 0
    Rules rules;
    ScoreWeights weights;
    MutateLimits limits;
    uint64_t seed = 1;
    int rounds = 200;       // battles per generation
    int threads = 0;        // 0 = half the hardware threads
    // Selection. Parent and children fight in the same battles, so each round gives a
    // paired difference. A child takes over only if its average lead is above `margin`
    // points per round AND above `confidence` standard errors (2.0 = clearly better,
    // 0 = any lead wins, which lets lucky but equal children drift the lineage).
    double margin = 0.0;
    double confidence = 2.0;
    // Outsider (gauntlet) rounds: each contestant also fights alone against three
    // fixed bots on the same seeds, so fitness includes strength outside its own
    // family. `outsider` is hunter, scavenger, camper, wanderer, a .gb file path,
    // or up to three of those separated by commas (one name fills all three seats).
    std::string outsider = "hunter";
    int outsiderRounds = 50;       // gauntlet rounds per generation (4 battles each), 0 = off
    double outsiderWeight = 0.5;   // share of fitness from gauntlet rounds (0..1)
    // Confirmation: a child that passes selection must lead again on fresh battles
    // it was not selected on, or the champion holds. Removes lucky takeovers.
    int confirmRounds = 200;       // fresh family rounds (gauntlet scaled to match), 0 = off
    double confirmConfidence = 1.0; // standard errors the fresh lead must clear
    // Prune: every N generations, if the champion changed, delete statements that
    // change nothing in any of `pruneRounds` test battles (dead code only).
    int pruneEvery = 25;           // 0 = off
    int pruneRounds = 100;
    // Neutral filter: a child that behaves exactly like the champion (same moves, energy and
    // results in every one of `neutralRounds` test battles) is re-mutated, up to
    // `neutralRetries` more tries. If it is still identical it fights but cannot take over,
    // so lucky copies no longer steer the lineage. neutralRounds 0 = off.
    int neutralRounds = 20;
    int neutralRetries = 3;
    // Held-out check: the champion against bots selection never uses, on fixed seeds.
    // Training score rising while this stays flat means it is fitting its opponents.
    std::string holdout = "scavenger, wanderer, camper";
    int holdoutEvery = 25;   // 0 = off
    int holdoutRounds = 100;
    // Archive of past champions: one is added every `archiveEvery` generations and the
    // archive is thinned to `archiveSize`, keeping a spread from oldest to newest.
    int archiveEvery = 1000; // 0 = off
    int archiveSize = 12;
    // History check: does the champion beat each archived champion on its home turf
    // (champion vs three copies of it, compared with the old champion in the same spot)?
    int historyEvery = 250;  // 0 = off
    int historyRounds = 40;
    // Gauntlet seats (0-3) filled by randomly drawn archived champions instead of the
    // outsider bots, so a child that forgets how to beat older versions loses fitness.
    int outsiderPast = 1;
    int benchEvery = 25;    // test the champion against the sample bots every N generations (0 = off)
    int benchRounds = 100;
    int replayEvery = 0;    // save a replay of round 1 every N generations (0 = off)
};

// Applies one setting by name, e.g. ("w_kill", "3"). Returns false with a
// message for unknown keys or bad values. See settingsHelp() for the list.
bool applySetting(EvolveSettings& s, const std::string& key, const std::string& value, std::string& err);
bool loadSettingsFile(const std::string& path, EvolveSettings& s, std::string& err);
std::string settingsText(const EvolveSettings& s); // every key, in file format
const char* settingsHelp();

} // namespace gb
