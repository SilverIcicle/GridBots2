#include <filesystem>
// gridbots command line: run one battle, run many, or check a script.
#include "arena.hpp"
#include "evolve.hpp"
#include "replay.hpp"
#include "score.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <atomic>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace gb;

namespace {

struct Bot {
    std::string path, name;
    Program prog;
};

bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::string stem(const std::string& path) {
    size_t s = path.find_last_of("/\\");
    std::string n = s == std::string::npos ? path : path.substr(s + 1);
    size_t d = n.find_last_of('.');
    return d == std::string::npos || d == 0 ? n : n.substr(0, d);
}

bool loadBot(const std::string& path, Bot& b) {
    std::string src;
    if (!readFile(path, src)) {
        std::fprintf(stderr, "cannot read %s\n", path.c_str());
        return false;
    }
    CompileError err;
    if (!compile(src, b.prog, err)) {
        std::fprintf(stderr, "%s:%d: error: %s\n", path.c_str(), err.line, err.message.c_str());
        return false;
    }
    b.path = path;
    b.name = stem(path);
    return true;
}

const char* kColors[4] = {"\x1b[91m", "\x1b[92m", "\x1b[94m", "\x1b[95m"};
const char* kArrows[4] = {"^", ">", "v", "<"};
const char* kDirNames[4] = {"N", "E", "S", "W"};

void render(const Arena& a, const std::vector<std::string>& names) {
    const Rules& R = a.rules();
    std::string out = "\x1b[H";
    std::vector<std::string> cells((size_t)R.width * R.height, "\x1b[90m.\x1b[0m");
    for (auto& w : a.wallList()) // built walls in yellow, maze walls in blue
        cells[w.second * R.width + w.first] = a.wallHp(w.first, w.second) ? "\x1b[33m%\x1b[0m" : "\x1b[34m#\x1b[0m";
    for (auto& b : a.batteryList()) cells[b.second * R.width + b.first] = "\x1b[93m+\x1b[0m";
    if (R.buildCost > 0) { // mines (hidden from robots) as a dim ',' and turrets as 'T', in the owner's color
        for (int y = 0; y < R.height; ++y)
            for (int x = 0; x < R.width; ++x)
                if (a.mineAt(x, y) >= 0) cells[y * R.width + x] = std::string(kColors[a.mineAt(x, y) % 4]) + ",\x1b[0m";
        for (auto& t : a.turrets()) cells[t.y * R.width + t.x] = std::string(kColors[t.owner % 4]) + "T\x1b[0m";
        for (int y = 0; y < R.height; ++y) // tripwires (hidden from robots) as a quote mark
            for (int x = 0; x < R.width; ++x)
                if (a.tripAt(x, y) >= 0) cells[y * R.width + x] = std::string(kColors[a.tripAt(x, y) % 4]) + "'\x1b[0m";
        for (auto& c : a.chargers()) cells[c.y * R.width + c.x] = std::string(kColors[c.owner % 4]) + "C\x1b[0m";
        for (auto& c : a.clouds())
            for (int i = 0; i < c.n; ++i) cells[c.y[i] * R.width + c.x[i]] = "\x1b[37m~\x1b[0m";
    }
    for (auto& c : a.clones()) // decoy clones: a 'd' in the builder's color
        if (c.alive) cells[c.y * R.width + c.x] = std::string(kColors[c.owner % 4]) + "d\x1b[0m";
    for (auto& r : a.robots())
        if (r.alive)
            cells[r.y * R.width + r.x] = std::string(kColors[r.id % 4]) + (r.defending ? "O" : kArrows[r.dir]) + "\x1b[0m";
    for (int y = 0; y < R.height; ++y) {
        for (int x = 0; x < R.width; ++x) {
            out += cells[y * R.width + x];
            out += ' ';
        }
        out += "\x1b[K\n";
    }
    out += "tick " + std::to_string(a.tickCount()) + "   batteries left " + std::to_string(a.batteryList().size()) + "\x1b[K\n";
    for (auto& r : a.robots()) {
        char line[160];
        std::snprintf(line, sizeof line, "%s%d %-14s\x1b[0m energy %3d  at (%2d,%2d) %s  kills %d  %s\x1b[K\n",
                      kColors[r.id % 4], r.id + 1, names[r.id].c_str(), r.energy, r.x, r.y, kDirNames[r.dir],
                      r.kills, r.alive ? "" : "DEAD");
        out += line;
    }
    std::fputs(out.c_str(), stdout);
    std::fflush(stdout);
}

void printResult(const Arena& a, const std::vector<std::string>& names) {
    auto rk = a.ranks();
    std::printf("\nFinished after %d ticks.\n", a.tickCount());
    std::printf("%-5s %-16s %6s %6s %7s %8s %8s %7s\n", "Place", "Bot", "Kills", "Alive", "Energy", "DmgDealt", "Refuels", "Strikes");
    std::vector<int> order(a.robots().size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
    std::stable_sort(order.begin(), order.end(), [&](int p, int q) { return rk[p] < rk[q]; });
    for (int i : order) {
        const Robot& r = a.robots()[i];
        std::printf("%-5d %-16s %6d %6s %7d %8d %8d %7d\n", rk[i], names[i].c_str(), r.kills,
                    r.alive ? "yes" : "no", r.energy, r.damageDealt, r.refuels, r.strikes);
    }
    if (a.rules().buildCost > 0) { // building on: walls built/standing/helped break, mines, turrets
        std::printf("\n%-16s %6s %8s %6s %6s %6s %8s %6s\n", "Bot", "Walls", "Standing", "Broke", "Mines",
                    "Blasts", "Turrets", "Shots");
        for (int i : order) {
            const Robot& r = a.robots()[i];
            std::printf("%-16s %6d %8d %6d %6d %6d %8d %6d\n", names[i].c_str(), r.wallsBuilt, r.wallsUp,
                        r.wallsBroken, r.minesLaid, r.mineHits, r.turretsBuilt, r.turretHits);
        }
        std::printf("\n%-16s %6s %7s %8s %7s %6s %6s %6s %8s\n", "Bot", "Decoys", "Struck", "Chargers", "Charged",
                    "Trips", "Alerts", "Smoke", "Portals");
        for (int i : order) {
            const Robot& r = a.robots()[i];
            std::printf("%-16s %6d %7d %8d %7d %6d %6d %6d %8d\n", names[i].c_str(), r.decoysBuilt, r.decoysStruck,
                        r.chargersBuilt, r.charged, r.tripsBuilt, r.alerts, r.smokesBuilt, r.portals);
        }
        std::printf("\n%-16s %6s %6s %6s %6s %6s %6s %7s %7s %7s %6s\n", "Bot", "Shocks", "SHits", "Snares",
                    "SnHits", "Bombs", "BHits", "Harv", "HarvE", "Shields", "Blocks");
        for (int i : order) {
            const Robot& r = a.robots()[i];
            std::printf("%-16s %6d %6d %6d %6d %6d %6d %7d %7d %7d %6d\n", names[i].c_str(), r.shockwaves,
                        r.shockwaveHits, r.snaresLaid, r.snareHits, r.bombsLaid, r.bombHits, r.harvestersBuilt,
                        r.harvested, r.shieldsBuilt, r.shieldBlocks);
        }
    }
}

uint64_t randomSeed() {
    std::random_device rd;
    return (((uint64_t)rd() << 32) ^ rd()) % 999999999ULL + 1;
}

void usage() {
    std::puts(
        "gridbots - program a robot, then watch it fight\n"
        "\n"
        "  gridbots run    bot1.gb bot2.gb [bot3.gb bot4.gb] [options]   one battle\n"
        "  gridbots match  bot1.gb ... [options]                         many battles, totals\n"
        "  gridbots evolve start.gb [up to 3 more] --out DIR [options]  evolve a script\n"
        "  gridbots evolve --resume DIR [options]                        continue a run\n"
        "  gridbots check  script.gb                                     compile only\n"
        "  gridbots fmt    script.gb                                     print in standard form\n"
        "  gridbots mutate script.gb --tier micro|local|macro [--seed N] show one mutation\n"
        "  gridbots map    [--seed N] [--set wall_density=N]             print the maze for a seed\n"
        "\n"
        "options:\n"
        "  --seed N|random   random seed (default 1); the word random picks one and prints it\n"
        "  --watch [MS]      run: animate in the terminal, MS per tick (default 40)\n"
        "  --replay FILE     run: write a JSON replay for viewer/replay.html\n"
        "  --rounds N        battles per match (default 100) or per generation (default 200)\n"
        "  --generations N   evolve: generations to run this session (default 100, 0 = until Ctrl+C)\n"
        "  --threads N       evolve/match: worker threads (default: half the cores)\n"
        "  --config FILE     load key = value settings (see below)\n"
        "  --set KEY=VALUE   change one setting, e.g. --set w_kill=3 (repeatable)\n"
        "  --map open|maze   open arena (default) or seed-generated walls; same as --set map=maze\n"
        "  --damage N --scan-range N --budget N --batteries N   rule shortcuts\n"
        "\n"
        "settings keys:");
    std::fputs(settingsHelp(), stdout);
}

bool readSource(const std::string& path, std::string& src) {
    if (!readFile(path, src)) { std::fprintf(stderr, "cannot read %s\n", path.c_str()); return false; }
    return true;
}

int cmdFmt(const std::string& path) {
    std::string src;
    if (!readSource(path, src)) return 1;
    Block ast;
    CompileError e;
    if (!parse(src, ast, e)) { std::fprintf(stderr, "%s:%d: error: %s\n", path.c_str(), e.line, e.message.c_str()); return 1; }
    std::fputs(printScript(ast).c_str(), stdout);
    return 0;
}

int cmdMutate(const std::string& path, const std::string& tierName, uint64_t seed, const MutateLimits& lim) {
    std::string src;
    if (!readSource(path, src)) return 1;
    Block ast, out;
    CompileError e;
    if (!parse(src, ast, e)) { std::fprintf(stderr, "%s:%d: error: %s\n", path.c_str(), e.line, e.message.c_str()); return 1; }
    Tier t = tierName == "micro" ? Tier::Micro : tierName == "local" ? Tier::Local : tierName == "macro" ? Tier::Macro : Tier::Clone;
    if (t == Tier::Clone) { std::fprintf(stderr, "--tier must be micro, local or macro\n"); return 1; }
    Rng rng(deriveSeed(seed, SS_MUTATE));
    std::string summary;
    if (!mutate(ast, t, rng, lim, out, summary)) { std::fprintf(stderr, "no valid %s mutation found\n", tierName.c_str()); return 1; }
    std::printf("# %s mutation (seed %llu): %s\n%s", tierName.c_str(), (unsigned long long)seed, summary.c_str(),
                printScript(out).c_str());
    return 0;
}

volatile std::sig_atomic_t gStop = 0;
void onSignal(int) { gStop = 1; }

int cmdEvolve(EvolveSettings s, const std::vector<std::string>& files, const std::string& outDir,
              const std::string& resumeDir, int generations, bool seedGiven) {
    std::unique_ptr<Evolver> evPtr;
    std::string err, dir;
    if (!resumeDir.empty()) {
        dir = resumeDir;
        EvolveSettings saved;
        int nextGen = 0, nextId = 0, prunedId = -1;
        Genome champ;
        if (!runLoad(dir, saved, nextGen, nextId, champ, err, &prunedId)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        // The run's own settings win, except how many threads to use this session.
        saved.threads = s.threads;
        s = saved;
        evPtr = std::make_unique<Evolver>(s);
        evPtr->resume(nextGen, nextId, champ, prunedId);
        runLoadArchive(dir, *evPtr);
        runLoadBest(dir, *evPtr);
        std::printf("resuming %s at generation %d (seed %llu), champion #%d\n", dir.c_str(), nextGen,
                    (unsigned long long)s.seed, champ.id);
    } else {
        if (files.empty()) { std::fprintf(stderr, "give 1 to 4 starting scripts\n"); return 1; }
        std::vector<std::string> srcs;
        for (auto& f : files) {
            std::string src;
            if (!readSource(f, src)) return 1;
            srcs.push_back(src);
            Block ast;
            CompileError pe;
            if (parse(src, ast, pe)) { // a start over the size limits gets almost no valid mutations
                const int n = countStatements(ast), dep = blockDepth(ast);
                if (n > s.limits.maxStatements)
                    std::printf("note: %s has %d statements, over max_statements = %d, so most mutations of it are "
                                "rejected; add --set max_statements=%d\n",
                                f.c_str(), n, s.limits.maxStatements, n + 50);
                if (dep > s.limits.maxDepth)
                    std::printf("note: %s is nested %d deep, over max_depth = %d; add --set max_depth=%d\n", f.c_str(),
                                dep, s.limits.maxDepth, dep);
            }
        }
        if (!seedGiven) s.seed = randomSeed();
        dir = outDir.empty() ? "runs/run_" + std::to_string(s.seed) : outDir;
        evPtr = std::make_unique<Evolver>(s);
        if (!evPtr->start(srcs, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (!runCreate(dir, s, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("new run in %s, seed %llu, %d rounds per generation\n", dir.c_str(),
                    (unsigned long long)s.seed, s.rounds);
    }
    Evolver& ev = *evPtr;
    if (!ev.outsiderError().empty()) std::printf("note: %s; outsider rounds are off\n", ev.outsiderError().c_str());
    if (!ev.holdoutError().empty()) std::printf("note: %s; the holdout check is off\n", ev.holdoutError().c_str());
    if (!ev.archive().empty()) std::printf("archive: %d past champions\n", (int)ev.archive().size());
    if (ev.hasBest())
        std::printf("best so far: #%d, held-out %.2f in generation %d (best.gb)\n", ev.best().id, ev.bestHoldout(),
                    ev.bestGen());
    std::signal(SIGINT, onSignal);

    const int rounds = std::max(1, s.rounds);
    const auto t0 = std::chrono::steady_clock::now();
    int done = 0;
    while (!gStop && (generations <= 0 || done < generations)) {
        GenerationResult r = ev.step();
        runRecord(dir, ev, r);
        ++done;
        const bool show = r.changed || r.hasBench || r.hasHoldout || r.pruned > 0 || r.failedConfirm > 0 || r.gen % 10 == 0 ||
                          done == generations;
        if (show) {
            double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const Genome& c = ev.champion();
            std::printf("gen %6d  champ #%-6d %-6s %6.2f pts/round  wins %3d%%  %3d stmts", r.gen, c.id,
                        r.changed ? tierName(ev.contestants()[r.winner].origin) : "held", r.slots[r.winner].points / rounds,
                        r.slots[r.winner].wins * 100 / rounds, countStatements(c.ast));
            if (r.changed) std::printf("  (+%.2f, %.1f SE)", r.slots[r.winner].lead,
                                       r.slots[r.winner].lead / std::max(r.slots[r.winner].leadSE, 1e-9));
            if (r.outsiderRounds > 0)
                std::printf("  outsider %5.2f", r.slots[r.winner].outPoints / r.outsiderRounds);
            if (r.changed && r.confirmSlot >= 0)
                std::printf("  confirmed (+%.2f, %.1f SE)", r.confirmLead, r.confirmLead / std::max(r.confirmSE, 1e-9));
            if (r.failedConfirm > 0) std::printf("  %d failed confirmation", r.failedConfirm);
            if (r.pruned > 0) std::printf("  pruned %d stmts", r.pruned);
            if (r.hasBench) std::printf("  bench %6.2f", r.bench);
            if (r.hasHoldout) std::printf("  holdout %6.2f%s", r.holdout, r.newBest ? " (new best)" : "");
            if (r.neutralBarred > 0) std::printf("  %d identical", r.neutralBarred);
            std::printf("  %.1f gen/s\n", done / std::max(secs, 1e-9));
            if (!r.history.empty()) {
                double sum = 0;
                int losses = 0;
                const HistoryEntry* worst = &r.history[0];
                for (auto& h : r.history) {
                    sum += h.lead;
                    if (h.lead < -2 * h.se) ++losses;
                    if (h.lead < worst->lead) worst = &h;
                }
                std::printf("           history vs %d past champions: mean %+.2f, worst %+.2f vs #%d (gen %d), "
                            "clearly behind %d\n",
                            (int)r.history.size(), sum / r.history.size(), worst->lead, worst->id, worst->gen, losses);
            }
            std::fflush(stdout);
        }
    }
    std::printf("stopped after generation %d. champion: %s/champion.gb\n", ev.nextGeneration() - 1, dir.c_str());
    std::printf("continue with: gridbots evolve --resume %s\n", dir.c_str());
    return 0;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(h, &mode)) SetConsoleMode(h, mode | 0x0004); // enable ANSI colours
#endif
    { // outsider/holdout bots given by name: ./bots, then next to the program and its bots folder
        gb::addBotSearchDir("bots");
        std::error_code ec;
#ifdef _WIN32
        char exeBuf[MAX_PATH] = {};
        const DWORD exeLen = GetModuleFileNameA(nullptr, exeBuf, MAX_PATH);
        const auto exeDir = exeLen > 0 ? std::filesystem::path(exeBuf).parent_path()
                                       : std::filesystem::absolute(argv[0], ec).parent_path();
#else
        const auto exeDir = std::filesystem::absolute(argv[0], ec).parent_path();
#endif
        if (!ec && !exeDir.empty()) {
            gb::addBotSearchDir(exeDir.string());
            gb::addBotSearchDir((exeDir / "bots").string());
        }
    }
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (argc < 3 && cmd != "map") { usage(); return argc < 2 ? 0 : 1; }

    EvolveSettings es;
    Rules& rules = es.rules;
    bool seedGiven = false;
    int watchMs = -1, rounds = -1, generations = 100;
    std::string replayPath, outDir, resumeDir, tier = "micro";
    std::vector<std::string> files;
    std::string err;
    auto allDigits = [](const char* s) {
        if (!s || !*s) return false;
        for (; *s; ++s) if (!std::isdigit((unsigned char)*s)) return false;
        return true;
    };
    auto parseIntArg = [&](int& i, const std::string& opt, int& dst) -> bool {
        if (i + 1 >= argc) { std::fprintf(stderr, "option %s requires a value\n", opt.c_str()); return false; }
        const char* v = argv[++i];
        char* end = nullptr;
        long x = std::strtol(v, &end, 10);
        if (end == v || *end) { std::fprintf(stderr, "option %s: bad integer '%s'\n", opt.c_str(), v); return false; }
        dst = (int)x;
        return true;
    };
    auto needVal = [&](int& i, const std::string& opt, std::string& dst) -> bool {
        if (i + 1 >= argc) { std::fprintf(stderr, "option %s requires a value\n", opt.c_str()); return false; }
        dst = argv[++i];
        return true;
    };
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--seed") {
            std::string v;
            if (!needVal(i, a, v)) return 1;
            seedGiven = true;
            if (v == "random") {
                es.seed = randomSeed();
                std::printf("random seed: %llu\n", (unsigned long long)es.seed);
            } else if (!applySetting(es, "seed", v, err)) {
                std::fprintf(stderr, "--seed %s: %s\n", v.c_str(), err.c_str());
                return 1;
            }
        }
        else if (a == "--watch") {
            watchMs = 40;
            if (i + 1 < argc && allDigits(argv[i + 1])) watchMs = std::atoi(argv[++i]);
        }
        else if (a == "--replay") { if (!needVal(i, a, replayPath)) return 1; }
        else if (a == "--rounds") { if (!parseIntArg(i, a, rounds)) return 1; }
        else if (a == "--generations") { if (!parseIntArg(i, a, generations)) return 1; }
        else if (a == "--threads") { if (!parseIntArg(i, a, es.threads)) return 1; }
        else if (a == "--out") { if (!needVal(i, a, outDir)) return 1; }
        else if (a == "--resume") { if (!needVal(i, a, resumeDir)) return 1; }
        else if (a == "--tier") { if (!needVal(i, a, tier)) return 1; }
        else if (a == "--config") {
            std::string cfg;
            if (!needVal(i, a, cfg)) return 1;
            const uint64_t beforeSeed = es.seed;
            if (!loadSettingsFile(cfg, es, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::string cfgSrc;
            if (es.seed != beforeSeed || (readFile(cfg, cfgSrc) && cfgSrc.find("seed") != std::string::npos))
                seedGiven = true;
        }
        else if (a == "--set") {
            std::string kv;
            if (!needVal(i, a, kv)) return 1;
            size_t eq = kv.find('=');
            if (eq == std::string::npos || !applySetting(es, kv.substr(0, eq), kv.substr(eq + 1), err)) {
                std::fprintf(stderr, "--set %s: %s\n", kv.c_str(), eq == std::string::npos ? "expected KEY=VALUE" : err.c_str());
                return 1;
            }
            std::string k = kv.substr(0, eq);
            size_t ka = k.find_first_not_of(" \t"), kb = k.find_last_not_of(" \t");
            if (ka != std::string::npos && k.substr(ka, kb - ka + 1) == "seed") seedGiven = true;
        }
        else if (a == "--map") {
            std::string mv;
            if (!needVal(i, a, mv)) return 1;
            if (!applySetting(es, "map", mv, err)) { std::fprintf(stderr, "--map: use open or maze\n"); return 1; }
        }
        else if (a == "--damage") { if (!parseIntArg(i, a, rules.attackDamage)) return 1; }
        else if (a == "--scan-range") { if (!parseIntArg(i, a, rules.scanRange)) return 1; }
        else if (a == "--budget") { if (!parseIntArg(i, a, rules.vmBudget)) return 1; }
        else if (a == "--batteries") { if (!parseIntArg(i, a, rules.batteries)) return 1; }
        else if (a.rfind("--", 0) == 0) { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
        else files.push_back(a);
    }
    const uint64_t seed = es.seed;

    if (cmd == "evolve") {
        if (rounds > 0) es.rounds = rounds;
        return cmdEvolve(es, files, outDir, resumeDir, generations, seedGiven);
    }
    if (cmd == "map") { // preview: the maze a battle with this seed (or the fixed map_seed) gets
        rules.map = MAP_MAZE;
        Arena a(rules, {}, seed);
        int n = 0;
        for (int y = 0; y < rules.height; ++y) {
            std::string row;
            for (int x = 0; x < rules.width; ++x) {
                const bool w = a.isWall(x, y);
                n += w;
                row += w ? "##" : (a.hasBattery(x, y) ? "<>" : "  ");
            }
            std::printf("|%s|\n", row.c_str());
        }
        std::printf("%s %llu: %d wall tiles (%.1f%%), %zu batteries shown as <>\n",
                    rules.mapSeed ? "map_seed" : "battle seed",
                    (unsigned long long)(rules.mapSeed ? rules.mapSeed : seed), n,
                    100.0 * n / (rules.width * rules.height), a.batteryList().size());
        return 0;
    }
    if (cmd == "fmt") {
        if (files.empty()) { std::fprintf(stderr, "give a script file\n"); return 1; }
        return cmdFmt(files[0]);
    }
    if (cmd == "mutate") {
        if (files.empty()) { std::fprintf(stderr, "give a script file\n"); return 1; }
        const MutateLimits lim = mutateLimitsFor(es);
        return cmdMutate(files[0], tier, seed, lim);
    }
    if (rounds <= 0) rounds = 100;

    if (cmd == "check") {
        if (files.empty()) { std::fprintf(stderr, "give a script file\n"); return 1; }
        Bot b;
        if (!loadBot(files[0], b)) return 1;
        std::printf("%s: ok (%zu instructions, %zu variables)\n", b.path.c_str(), b.prog.code.size(), b.prog.varNames.size());
        return 0;
    }
    if (cmd != "run" && cmd != "match") { usage(); return 1; }
    if (files.empty() || files.size() > 4) { std::fprintf(stderr, "give 1 to 4 bot scripts\n"); return 1; }

    std::vector<Bot> bots(files.size());
    std::vector<const Program*> progs;
    std::vector<std::string> names;
    for (size_t i = 0; i < files.size(); ++i) {
        if (!loadBot(files[i], bots[i])) return 1;
        progs.push_back(&bots[i].prog);
        names.push_back(bots[i].name);
    }
    for (size_t i = 0; i < names.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            if (names[j] == bots[i].name) { names[i] += "_" + std::to_string(i + 1); break; }

    if (cmd == "run") {
        Arena arena(rules, progs, seed);
        Replay replay(arena, names, seed);
        const bool record = !replayPath.empty();
        if (watchMs >= 0) { std::fputs("\x1b[2J", stdout); render(arena, names); }
        while (!arena.over()) {
            arena.tick();
            if (record) replay.capture(arena);
            if (watchMs >= 0) {
                render(arena, names);
                std::this_thread::sleep_for(std::chrono::milliseconds(watchMs));
            }
        }
        printResult(arena, names);
        if (record) {
            std::ofstream f(replayPath, std::ios::binary);
            f << replay.json(arena);
            f.close();
            if (!f) { std::fprintf(stderr, "failed to write replay %s\n", replayPath.c_str()); return 1; }
            std::printf("replay written to %s\n", replayPath.c_str());
        }
        return 0;
    }

    // match: every bot plays every round; points use the evolution scoring weights
    const int n = (int)progs.size();
    std::vector<std::vector<double>> pts(rounds);
    std::vector<std::vector<int>> rks(rounds), kl(rounds), st(rounds);
    std::vector<int> len(rounds);
    std::vector<std::thread> pool;
    std::atomic<int> next{0};
    auto work = [&] {
        for (int r; (r = next.fetch_add(1)) < rounds;) {
            Arena arena(rules, progs, seed + (uint64_t)r);
            while (!arena.over()) arena.tick();
            pts[r] = scoreBattle(arena, es.weights);
            rks[r] = arena.ranks();
            for (auto& rb : arena.robots()) { kl[r].push_back(rb.kills); st[r].push_back(rb.strikes); }
            len[r] = arena.tickCount();
        }
    };
    int threads = std::min(rounds, std::max(1, es.threads > 0 ? es.threads : defaultThreads()));
    for (int t = 1; t < threads; ++t) pool.emplace_back(work);
    work();
    for (auto& th : pool) th.join();

    std::vector<double> points(n, 0), avgPlace(n, 0);
    std::vector<int> wins(n, 0), kills(n, 0), strikes(n, 0);
    long long totalTicks = 0;
    for (int r = 0; r < rounds; ++r) {
        for (int i = 0; i < n; ++i) {
            points[i] += pts[r][i];
            avgPlace[i] += rks[r][i];
            if (rks[r][i] == 1) ++wins[i];
            kills[i] += kl[r][i];
            strikes[i] += st[r][i];
        }
        totalTicks += len[r];
    }
    std::printf("%d rounds, seeds %llu..%llu, avg length %.0f ticks%s\n", rounds, (unsigned long long)seed,
                (unsigned long long)(seed + rounds - 1), (double)totalTicks / rounds,
                rules.map == MAP_MAZE ? (rules.mapSeed ? ", one fixed maze" : ", a new maze each round") : "");
    std::printf("%-16s %8s %9s %6s %8s %6s %8s\n", "Bot", "Points", "Pts/round", "Wins", "AvgPlace", "Kills", "Strikes");
    for (int i = 0; i < n; ++i)
        std::printf("%-16s %8.1f %9.2f %6d %8.2f %6d %8d\n", names[i].c_str(), points[i], points[i] / rounds, wins[i],
                    avgPlace[i] / rounds, kills[i], strikes[i]);
    return 0;
}
