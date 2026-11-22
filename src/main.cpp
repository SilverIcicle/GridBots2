// gridbots command line: run one battle, run many, or check a script.
#include "arena.hpp"
#include "evolve.hpp"
#include "replay.hpp"
#include "score.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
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
    for (auto& w : a.wallList()) cells[w.second * R.width + w.first] = "\x1b[34m#\x1b[0m";
    for (auto& b : a.batteryList()) cells[b.second * R.width + b.first] = "\x1b[93m+\x1b[0m";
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

volatile bool gStop = false;
void onSignal(int) { gStop = true; }

int cmdEvolve(EvolveSettings s, const std::vector<std::string>& files, const std::string& outDir,
              const std::string& resumeDir, int generations, bool seedGiven) {
    Evolver ev(s);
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
        ev = Evolver(s);
        ev.resume(nextGen, nextId, champ, prunedId);
        std::printf("resuming %s at generation %d (seed %llu), champion #%d\n", dir.c_str(), nextGen,
                    (unsigned long long)s.seed, champ.id);
    } else {
        if (files.empty()) { std::fprintf(stderr, "give 1 to 4 starting scripts\n"); return 1; }
        std::vector<std::string> srcs;
        for (auto& f : files) {
            std::string src;
            if (!readSource(f, src)) return 1;
            srcs.push_back(src);
        }
        if (!seedGiven) s.seed = randomSeed();
        dir = outDir.empty() ? "runs/run_" + std::to_string(s.seed) : outDir;
        ev = Evolver(s);
        if (!ev.start(srcs, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (!runCreate(dir, s, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("new run in %s, seed %llu, %d rounds per generation\n", dir.c_str(),
                    (unsigned long long)s.seed, s.rounds);
    }
    if (!ev.outsiderError().empty()) std::printf("note: %s; outsider rounds are off\n", ev.outsiderError().c_str());
    std::signal(SIGINT, onSignal);

    const int rounds = std::max(1, s.rounds);
    const auto t0 = std::chrono::steady_clock::now();
    int done = 0;
    while (!gStop && (generations <= 0 || done < generations)) {
        GenerationResult r = ev.step();
        runRecord(dir, ev, r);
        ++done;
        const bool show = r.changed || r.bench >= 0 || r.pruned > 0 || r.failedConfirm > 0 || r.gen % 10 == 0 ||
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
            if (r.bench >= 0) std::printf("  bench %6.2f", r.bench);
            std::printf("  %.1f gen/s\n", done / std::max(secs, 1e-9));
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
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (argc < 3 && cmd != "map") { usage(); return argc < 2 ? 0 : 1; }

    EvolveSettings es;
    Rules& rules = es.rules;
    bool seedGiven = false;
    int watchMs = -1, rounds = -1, generations = 100;
    std::string replayPath, outDir, resumeDir, tier = "micro";
    std::vector<std::string> files;
    std::string err;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        auto num = [&](int& dst) { if (i + 1 < argc) dst = std::atoi(argv[++i]); };
        if (a == "--seed" && i + 1 < argc) {
            std::string v = argv[++i];
            seedGiven = true;
            if (v == "random") {
                es.seed = randomSeed();
                std::printf("random seed: %llu\n", (unsigned long long)es.seed);
            } else es.seed = std::strtoull(v.c_str(), nullptr, 10);
        }
        else if (a == "--watch") {
            watchMs = 40;
            if (i + 1 < argc && std::isdigit((unsigned char)argv[i + 1][0])) watchMs = std::atoi(argv[++i]);
        }
        else if (a == "--replay" && i + 1 < argc) replayPath = argv[++i];
        else if (a == "--rounds") num(rounds);
        else if (a == "--generations") num(generations);
        else if (a == "--threads") num(es.threads);
        else if (a == "--out" && i + 1 < argc) outDir = argv[++i];
        else if (a == "--resume" && i + 1 < argc) resumeDir = argv[++i];
        else if (a == "--tier" && i + 1 < argc) tier = argv[++i];
        else if (a == "--config" && i + 1 < argc) {
            if (!loadSettingsFile(argv[++i], es, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            seedGiven = true;
        }
        else if (a == "--set" && i + 1 < argc) {
            std::string kv = argv[++i];
            size_t eq = kv.find('=');
            if (eq == std::string::npos || !applySetting(es, kv.substr(0, eq), kv.substr(eq + 1), err)) {
                std::fprintf(stderr, "--set %s: %s\n", kv.c_str(), eq == std::string::npos ? "expected KEY=VALUE" : err.c_str());
                return 1;
            }
            if (kv.substr(0, eq) == "seed") seedGiven = true;
        }
        else if (a == "--map" && i + 1 < argc) {
            if (!applySetting(es, "map", argv[++i], err)) { std::fprintf(stderr, "--map: use open or maze\n"); return 1; }
        }
        else if (a == "--damage") num(rules.attackDamage);
        else if (a == "--scan-range") num(rules.scanRange);
        else if (a == "--budget") num(rules.vmBudget);
        else if (a == "--batteries") num(rules.batteries);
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
    if (cmd == "fmt") return files.empty() ? 1 : cmdFmt(files[0]);
    if (cmd == "mutate") return files.empty() ? 1 : cmdMutate(files[0], tier, seed, es.limits);
    if (rounds <= 0) rounds = 100;

    if (cmd == "check") {
        Bot b;
        if (!loadBot(files.empty() ? "" : files[0], b)) return 1;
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
    int threads = es.threads > 0 ? es.threads : defaultThreads();
    for (int t = 1; t < std::max(1, threads); ++t) pool.emplace_back(work);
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
