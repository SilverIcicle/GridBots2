#include "evolve.hpp"
#include "replay.hpp"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

namespace gb {

bool makeGenome(const std::string& source, Genome& g, std::string& err) {
    CompileError ce;
    if (!parse(source, g.ast, ce) || !compileAst(g.ast, g.prog, ce)) {
        err = "line " + std::to_string(ce.line) + ": " + ce.message;
        return false;
    }
    g.source = printScript(g.ast);
    return true;
}

namespace {

// Opponents for the benchmark: the sample bots shipped in bots/.
const char* kBenchSources[3] = {
    // hunter
    "if attacked then\n  turn hit_dir\n  attack\nend\n"
    "scan ahead 1\n"
    "if seen == ENEMY then\n  attack\nelif seen == WALL then\n  turn right\n"
    "elif seen == BATTERY and energy < 400 then\n  move\n  refuel\n"
    "else\n  if rand(12) == 0 then turn right\n  move\nend\n",
    // scavenger
    "if attacked then\n  turn hit_dir\n  attack\nend\n"
    "scan ahead 1\nif seen == ENEMY then\n  attack\nend\n"
    "if energy < 300 and have == 0 then\n  tx = x + rand(21) - 10\n  ty = y + rand(21) - 10\n"
    "  scan at tx, ty\n  if seen == BATTERY then\n    bx = tx\n    by = ty\n    have = 1\n  end\nend\n"
    "if have == 1 then\n  if x == bx and y == by then\n    refuel\n    have = 0\n  else\n    want = dir\n"
    "    if x < bx then\n      want = EAST\n    elif x > bx then\n      want = WEST\n"
    "    elif y < by then\n      want = SOUTH\n    elif y > by then\n      want = NORTH\n    end\n"
    "    if dir != want then turn want\n    move\n  end\n"
    "else\n  if seen == WALL then turn right\n  if rand(10) == 0 then turn left\n  move\nend\n",
    // camper
    "if attacked then\n  defend\nend\nscan ahead 1\nif seen == ENEMY then\n  attack\nelse\n  turn right\nend\n"};

const char* kWandererSource =
    "scan ahead 1\nif seen == ENEMY then\n  attack\nelif seen == WALL then\n  turn rand(4)\n"
    "else\n  if rand(6) == 0 then turn rand(4)\n  move\nend\n";

struct RoundOut {
    double pts[4] = {};
    int rank[4] = {}, kills[4] = {}, damage[4] = {}, refuels[4] = {}, strikes[4] = {};
    int ticks = 0;
};

// Slots are shuffled per round so no program always gets robot index 0.
void slotOrder(uint64_t roundSeed, int order[4]) {
    for (int i = 0; i < 4; ++i) order[i] = i;
    Rng orng(deriveSeed(roundSeed, SS_ORDER));
    for (int i = 3; i > 0; --i) std::swap(order[i], order[orng.below(i + 1)]);
}

// Plays one battle; results are mapped back to the caller's slot order.
RoundOut playRound(const EvolveSettings& s, const std::array<const Program*, 4>& progs, uint64_t roundSeed) {
    int order[4];
    slotOrder(roundSeed, order);
    std::vector<const Program*> p(4);
    for (int i = 0; i < 4; ++i) p[i] = progs[order[i]];
    Arena a(s.rules, p, roundSeed);
    while (!a.over()) a.tick();
    const auto pts = scoreBattle(a, s.weights);
    const auto rk = a.ranks();
    RoundOut o;
    for (int i = 0; i < 4; ++i) {
        const int slot = order[i];
        const Robot& r = a.robots()[i];
        o.pts[slot] = pts[i];
        o.rank[slot] = rk[i];
        o.kills[slot] = r.kills;
        o.damage[slot] = r.damageDealt;
        o.refuels[slot] = r.refuels;
        o.strikes[slot] = r.strikes;
    }
    o.ticks = a.tickCount();
    return o;
}

// Everything a battle decided, folded into one number. Two scripts that give the
// same fingerprint on a seed behaved identically in that battle.
uint64_t battleFingerprint(const EvolveSettings& s, const std::array<const Program*, 4>& progs, uint64_t roundSeed) {
    int order[4];
    slotOrder(roundSeed, order);
    std::vector<const Program*> p(4);
    for (int i = 0; i < 4; ++i) p[i] = progs[order[i]];
    Arena a(s.rules, p, roundSeed);
    uint64_t h = 0;
    while (!a.over()) { // fold in every tick, so a change that ends in the same place still shows
        a.tick();
        for (const Robot& r : a.robots())
            h = mix64(h ^ ((uint64_t)(r.x & 0xFFFF) | (uint64_t)(r.y & 0xFFFF) << 16 | (uint64_t)r.dir << 32 |
                           (uint64_t)(r.energy & 0xFFFFF) << 34 | (uint64_t)r.act.kind << 56) ^
                     mix64((uint64_t)(uint32_t)r.act.a << 32 | (uint32_t)r.act.b));
    }
    h = mix64(h ^ (uint64_t)a.tickCount());
    for (const Robot& r : a.robots()) {
        const int64_t f[] = {r.x, r.y, r.dir, r.energy, r.alive, r.kills, r.deathTick,
                             r.damageDealt, r.damageTaken, r.strikes, r.refuels};
        for (int64_t v : f) h = mix64(h ^ (uint64_t)v);
    }
    return h;
}

void (*gThreadStartHook)() = nullptr;

void parallelFor(int n, int threads, const std::function<void(int)>& fn) {
    int t = threads > 0 ? threads : defaultThreads();
    t = std::max(1, std::min(t, n));
    std::atomic<int> next{0};
    auto work = [&] {
        for (int i; (i = next.fetch_add(1)) < n;) fn(i);
    };
    std::vector<std::thread> pool;
    for (int i = 1; i < t; ++i)
        pool.emplace_back([&] {
            if (gThreadStartHook) gThreadStartHook();
            work();
        });
    work();
    for (auto& th : pool) th.join();
}

// All battles that score one generation (or its confirmation).
//   family rounds:   the four contestants fight each other
//   gauntlet rounds: each contestant alone against the three outsiders, same seed
struct Eval {
    std::vector<RoundOut> fam;
    std::vector<std::array<double, 4>> gau;
};

Eval evaluate(const EvolveSettings& s, const std::array<const Program*, 4>& progs, uint64_t famBase, int famN,
              uint64_t gauBase, int gauN, const std::vector<Program>& outs, const std::array<bool, 4>& needGau) {
    Eval e;
    e.fam.resize(famN);
    e.gau.assign(gauN, {0, 0, 0, 0});
    parallelFor(famN + gauN, s.threads, [&](int t) {
        if (t < famN) {
            e.fam[t] = playRound(s, progs, deriveSeed(famBase, SS_ROUND, (uint64_t)t));
            return;
        }
        // One task per gauntlet round: its four battles share a seed (and so a maze), back to back.
        const int r = t - famN;
        for (int i = 0; i < 4; ++i) {
            if (!needGau[i]) continue;
            const std::array<const Program*, 4> line = {progs[i], &outs[0], &outs[1], &outs[2]};
            e.gau[r][i] = playRound(s, line, deriveSeed(gauBase, SS_OUTSIDER, (uint64_t)r)).pts[0];
        }
    });
    return e;
}

// Paired lead of slot i over slot 0: (1-w) * family lead + w * gauntlet lead.
void leadOf(const Eval& e, int i, double w, double& lead, double& se) {
    auto stats = [](auto&& diffAt, int n, double& mean, double& var) {
        double sum = 0, sq = 0;
        for (int r = 0; r < n; ++r) {
            const double d = diffAt(r);
            sum += d;
            sq += d * d;
        }
        mean = n ? sum / n : 0;
        var = n > 1 ? std::max(0.0, (sq - n * mean * mean) / (n - 1)) : 0.0;
    };
    const int nf = (int)e.fam.size(), ng = (int)e.gau.size();
    double mf, vf, mg = 0, vg = 0;
    stats([&](int r) { return e.fam[r].pts[i] - e.fam[r].pts[0]; }, nf, mf, vf);
    if (ng == 0) w = 0;
    else stats([&](int r) { return e.gau[r][i] - e.gau[r][0]; }, ng, mg, vg);
    lead = (1 - w) * mf + w * mg;
    se = std::sqrt((1 - w) * (1 - w) * vf / std::max(1, nf) + (ng ? w * w * vg / ng : 0.0));
}

} // namespace

void setWorkerThreadHook(void (*fn)()) { gThreadStartHook = fn; }

const char* builtinBot(const std::string& n) {
    if (n == "hunter") return kBenchSources[0];
    if (n == "scavenger") return kBenchSources[1];
    if (n == "camper") return kBenchSources[2];
    if (n == "wanderer") return kWandererSource;
    return nullptr;
}

Evolver::Evolver(const EvolveSettings& s) : s_(s) { loadOutsiders(); }

void Evolver::setSettings(const EvolveSettings& s) {
    const bool reload = s.outsider != s_.outsider;
    s_ = s;
    if (reload || outsiders_.size() != 3) loadOutsiders();
}

void Evolver::loadOutsiders() {
    outsiders_.clear();
    outsiderErr_.clear();
    std::vector<std::string> names;
    std::stringstream ss(s_.outsider);
    for (std::string part; std::getline(ss, part, ',');) {
        const size_t a = part.find_first_not_of(" \t"), b = part.find_last_not_of(" \t");
        if (a != std::string::npos) names.push_back(part.substr(a, b - a + 1));
    }
    if (names.empty() || names.size() > 3) { outsiderErr_ = "outsider needs 1 to 3 bot names or files"; return; }
    std::vector<Program> progs;
    for (const std::string& n : names) {
        std::string src;
        if (const char* b = builtinBot(n)) src = b;
        else {
            std::ifstream f(n, std::ios::binary);
            if (!f) { outsiderErr_ = "outsider '" + n + "' is not a sample bot or a readable file"; return; }
            std::stringstream t;
            t << f.rdbuf();
            src = t.str();
        }
        Program p;
        CompileError e;
        if (!compile(src, p, e)) {
            outsiderErr_ = "outsider '" + n + "' line " + std::to_string(e.line) + ": " + e.message;
            return;
        }
        progs.push_back(std::move(p));
    }
    for (int i = 0; i < 3; ++i) outsiders_.push_back(progs[i % progs.size()]);
}

uint64_t roundSetup(const EvolveSettings& s, int gen, int round, int order[4]) {
    const uint64_t rs = deriveSeed(deriveSeed(s.seed, SS_ROUND, (uint64_t)gen), SS_ROUND, (uint64_t)round);
    slotOrder(rs, order);
    return rs;
}

bool Evolver::start(const std::vector<std::string>& sources, std::string& err) {
    if (sources.empty() || sources.size() > 4) { err = "give 1 to 4 starting scripts"; return false; }
    pendingAncestors_.clear();
    for (size_t i = 0; i < sources.size(); ++i) {
        Genome g;
        if (!makeGenome(sources[i], g, err)) { err = "starting script " + std::to_string(i + 1) + ", " + err; return false; }
        g.id = nextId_++;
        g.edits = "ancestor";
        if (i == 0) champion_ = g;
        else pendingAncestors_.push_back(g);
    }
    gen_ = 0;
    return true;
}

void Evolver::resume(int nextGeneration, int nextId, const Genome& champion, int prunedId) {
    champion_ = champion;
    prunedId_ = prunedId;
    gen_ = nextGeneration;
    nextId_ = nextId;
    pendingAncestors_.clear();
}

void Evolver::breed() {
    slots_[0] = champion_;
    static const Tier tiers[3] = {Tier::Micro, Tier::Local, Tier::Macro};
    size_t anc = 0;
    int tierIdx = 0;
    for (int k = 1; k < 4; ++k) {
        if (anc < pendingAncestors_.size()) {
            slots_[k] = pendingAncestors_[anc++];
            continue;
        }
        const Tier want = tiers[tierIdx++];
        Rng rng(deriveSeed(s_.seed, SS_MUTATE, (uint64_t)gen_ * 4 + (uint64_t)k));
        Genome child;
        Tier got = Tier::Clone;
        std::string edits = "clone (no valid mutation found)";
        // Fall back to a neighbouring tier when a script has nothing to edit
        // at the requested scale (e.g. no numbers for a micro tweak).
        const Tier tryOrder[3][3] = {{Tier::Micro, Tier::Local, Tier::Macro},
                                     {Tier::Local, Tier::Macro, Tier::Micro},
                                     {Tier::Macro, Tier::Local, Tier::Micro}};
        for (Tier t : tryOrder[(int)want - 1]) {
            std::string sum;
            if (mutate(champion_.ast, t, rng, s_.limits, child.ast, sum)) {
                got = t;
                edits = sum;
                break;
            }
        }
        if (got == Tier::Clone) child.ast = champion_.ast;
        CompileError ce;
        compileAst(child.ast, child.prog, ce);
        child.source = printScript(child.ast);
        child.id = nextId_++;
        child.parent = champion_.id;
        child.born = gen_;
        child.origin = got;
        child.edits = edits;
        slots_[k] = std::move(child);
    }
    pendingAncestors_.clear();
}

std::string Evolver::label(int slot) const {
    const Genome& g = slots_[slot];
    std::string kind = slot == 0 ? "elite" : (g.edits == "ancestor" ? "ancestor" : tierName(g.origin));
    return kind + "#" + std::to_string(g.id);
}

GenerationResult Evolver::step() {
    breed();
    const int rounds = std::max(1, s_.rounds);
    const bool gauntlet = outsidersOn();
    const int gauN = gauntlet ? s_.outsiderRounds : 0;
    const double w = gauntlet ? s_.outsiderWeight : 0.0;
    std::array<const Program*, 4> progs;
    for (int i = 0; i < 4; ++i) progs[i] = &slots_[i].prog;

    // Family round seeds are unchanged from earlier versions (roundSetup relies on them).
    const uint64_t genSeed = deriveSeed(s_.seed, SS_ROUND, (uint64_t)gen_);
    const Eval ev = evaluate(s_, progs, genSeed, rounds, deriveSeed(s_.seed, SS_OUTSIDER, (uint64_t)gen_), gauN,
                             outsiders_, {true, true, true, true});

    GenerationResult res;
    res.gen = gen_;
    res.outsiderRounds = gauN;
    long long ticks = 0;
    for (const RoundOut& o : ev.fam) { // fixed order, so sums are identical for any thread count
        int firsts = 0;
        for (int i = 0; i < 4; ++i) firsts += o.rank[i] == 1 ? 1 : 0;
        for (int i = 0; i < 4; ++i) {
            SlotResult& sr = res.slots[i];
            sr.points += o.pts[i];
            sr.avgPlace += o.rank[i];
            sr.wins += (o.rank[i] == 1 && firsts == 1) ? 1 : 0;
            sr.kills += o.kills[i];
            sr.damage += o.damage[i];
            sr.refuels += o.refuels[i];
            sr.strikes += o.strikes[i];
        }
        ticks += o.ticks;
    }
    for (const auto& g : ev.gau)
        for (int i = 0; i < 4; ++i) res.slots[i].outPoints += g[i];
    for (auto& sr : res.slots) sr.avgPlace /= rounds;
    res.avgTicks = (double)ticks / rounds;

    // Selection on paired differences (same battles, so arena luck mostly cancels).
    for (int i = 1; i < 4; ++i) leadOf(ev, i, w, res.slots[i].lead, res.slots[i].leadSE);
    std::vector<int> qualified;
    for (int i = 1; i < 4; ++i) {
        const SlotResult& c = res.slots[i];
        if (c.lead > s_.margin && c.lead > s_.confidence * c.leadSE) qualified.push_back(i);
    }
    // Best lead first; equal leads go to the shorter script.
    std::stable_sort(qualified.begin(), qualified.end(), [&](int a, int b) {
        if (res.slots[a].lead != res.slots[b].lead) return res.slots[a].lead > res.slots[b].lead;
        return countStatements(slots_[a].ast) < countStatements(slots_[b].ast);
    });

    int best = 0;
    if (!qualified.empty() && s_.confirmRounds > 0) {
        // Re-test on fresh seeds. The selection battles flatter whoever won them
        // (winner's curse); fresh battles do not.
        const int cf = s_.confirmRounds;
        const int cg = gauN > 0 ? std::max(1, (int)std::lround((double)gauN * cf / rounds)) : 0;
        std::array<bool, 4> need = {true, false, false, false};
        for (int i : qualified) need[i] = true;
        const uint64_t cbase = deriveSeed(s_.seed, SS_CONFIRM, (uint64_t)gen_);
        const Eval ce = evaluate(s_, progs, cbase, cf, cbase, cg, outsiders_, need);
        for (int i : qualified) {
            double lead, se;
            leadOf(ce, i, w, lead, se);
            if (res.confirmSlot < 0) { res.confirmSlot = i; res.confirmLead = lead; res.confirmSE = se; }
            if (lead > s_.margin && lead > s_.confirmConfidence * se) {
                best = i;
                res.confirmSlot = i;
                res.confirmLead = lead;
                res.confirmSE = se;
                res.confirmed = true;
                break;
            }
            ++res.failedConfirm;
        }
    } else if (!qualified.empty()) {
        best = qualified[0];
    }
    res.winner = best;
    res.changed = best != 0;
    champion_ = slots_[best];

    if (s_.pruneEvery > 0 && gen_ > 0 && gen_ % s_.pruneEvery == 0 && champion_.id != prunedId_) prune(res);
    if (s_.benchEvery > 0 && gen_ % s_.benchEvery == 0) res.bench = benchmark(champion_);

    lastGen_ = gen_;
    ++gen_;
    return res;
}

// Removes dead code from the champion: one simplification at a time, kept only
// if every test battle comes out exactly the same (positions, energy, kills, ...).
// Behaviour is unchanged by construction, so fitness is too.
void Evolver::prune(GenerationResult& res) {
    res.pruneRan = true;
    const Program orig = champion_.prog;
    const bool gauntlet = outsidersOn();
    const int n = std::max(1, s_.pruneRounds);
    const uint64_t base = deriveSeed(s_.seed, SS_PRUNE, (uint64_t)gen_);
    // Even rounds: the script against three copies of the unpruned champion (its
    // usual family-like opponents). Odd rounds: against the outsiders.
    auto lineup = [&](const Program* p, int r) -> std::array<const Program*, 4> {
        if (gauntlet && (r & 1)) return {p, &outsiders_[0], &outsiders_[1], &outsiders_[2]};
        return {p, &orig, &orig, &orig};
    };
    std::vector<uint64_t> ref(n);
    parallelFor(n, s_.threads, [&](int r) {
        ref[r] = battleFingerprint(s_, lineup(&orig, r), deriveSeed(base, SS_ROUND, (uint64_t)r));
    });

    Block cur = champion_.ast;
    std::string notes;
    int removed = 0, tests = 0;
    const int maxTests = 600; // safety cap; a 40-statement script needs far fewer
    for (bool progress = true; progress && tests < maxTests;) {
        progress = false;
        for (Simplification& c : simplifications(cur)) {
            if (++tests > maxTests) break;
            Program p;
            CompileError e;
            if (!compileAst(c.ast, p, e)) continue;
            std::atomic<bool> differs{false};
            parallelFor(n, s_.threads, [&](int r) {
                if (differs.load(std::memory_order_relaxed)) return;
                if (battleFingerprint(s_, lineup(&p, r), deriveSeed(base, SS_ROUND, (uint64_t)r)) != ref[r])
                    differs = true;
            });
            if (differs) continue;
            cur = std::move(c.ast);
            removed += c.removed;
            notes += (notes.empty() ? "" : "; ") + c.what;
            progress = true;
            break; // positions shifted; list the candidates again
        }
    }
    prunedId_ = champion_.id;
    if (notes.empty()) return;

    Genome g;
    g.ast = std::move(cur);
    CompileError e;
    compileAst(g.ast, g.prog, e);
    g.source = printScript(g.ast);
    g.id = nextId_++;
    g.parent = champion_.id;
    g.born = gen_;
    g.origin = Tier::Prune;
    g.edits = notes;
    res.pruned = removed;
    res.prunedFrom = champion_.id;
    champion_ = std::move(g);
    prunedId_ = champion_.id;
}

double Evolver::benchmark(const Genome& g) const {
    static std::vector<Program> opponents;
    static std::once_flag once;
    std::call_once(once, [] {
        for (auto src : kBenchSources) {
            Program p;
            CompileError e;
            compile(src, p, e);
            opponents.push_back(std::move(p));
        }
    });
    const int rounds = std::max(1, s_.benchRounds);
    std::array<const Program*, 4> progs = {&g.prog, &opponents[0], &opponents[1], &opponents[2]};
    std::vector<double> pts(rounds);
    parallelFor(rounds, s_.threads, [&](int r) {
        pts[r] = playRound(s_, progs, deriveSeed(s_.seed, SS_BENCH, (uint64_t)r)).pts[0];
    });
    double sum = 0;
    for (double p : pts) sum += p;
    return sum / rounds;
}

std::string Evolver::replayJson(int round) const {
    if (lastGen_ < 0) return "";
    std::array<const Program*, 4> progs;
    std::array<std::string, 4> names;
    for (int i = 0; i < 4; ++i) {
        progs[i] = &slots_[i].prog;
        names[i] = label(i);
    }
    // Re-run the battle with recording on (deterministic, so it matches what was scored).
    int order[4];
    const uint64_t roundSeed = roundSetup(s_, lastGen_, round, order);
    std::vector<const Program*> p(4);
    std::vector<std::string> n(4);
    for (int i = 0; i < 4; ++i) { p[i] = progs[order[i]]; n[i] = names[order[i]]; }
    Arena a(s_.rules, p, roundSeed);
    Replay rec(a, n, roundSeed);
    while (!a.over()) { a.tick(); rec.capture(a); }
    return rec.json(a);
}

// ---------------------------------------------------------------- run directory
namespace {

std::string csvQuote(const std::string& s) {
    std::string o = "\"";
    for (char c : s) { if (c == '"') o += '"'; o += c; }
    return o + "\"";
}

std::string pad6(int n) {
    char b[16];
    std::snprintf(b, sizeof b, "%06d", n);
    return b;
}

std::string championFile(const Genome& g, const std::string& note) {
    std::string h = "# GridBots champion #" + std::to_string(g.id) + "\n";
    if (g.parent < 0) h += "# starting script\n";
    else h += "# born in generation " + std::to_string(g.born) + " as a " + tierName(g.origin) + " variant of #" +
              std::to_string(g.parent) + "\n# edits: " + g.edits + "\n";
    if (!note.empty()) h += "# " + note + "\n";
    return h + "\n" + g.source;
}

bool writeFile(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
    return (bool)f;
}

Tier tierFromName(const std::string& n) {
    if (n == "micro") return Tier::Micro;
    if (n == "local") return Tier::Local;
    if (n == "macro") return Tier::Macro;
    if (n == "prune") return Tier::Prune;
    return Tier::Clone;
}

} // namespace

bool runCreate(const std::string& dir, const EvolveSettings& s, std::string& err) {
    std::error_code ec;
    if (fs::exists(fs::path(dir) / "state.txt")) {
        err = dir + " already holds a run; use --resume " + dir + " to continue it or pick another --out";
        return false;
    }
    fs::create_directories(fs::path(dir) / "champions", ec);
    if (ec) { err = "cannot create " + dir + ": " + ec.message(); return false; }
    writeFile(fs::path(dir) / "settings.cfg", settingsText(s));
    std::string head = "generation,champion_id,changed,winner_slot";
    for (int i = 0; i < 4; ++i) {
        std::string p = "slot" + std::to_string(i);
        head += "," + p + "_label," + p + "_ppr," + p + "_wins," + p + "_kills";
    }
    head += ",avg_ticks,champion_statements,bench_ppr";
    head += ",slot0_out_ppr,slot1_out_ppr,slot2_out_ppr,slot3_out_ppr,confirm_slot,confirmed,confirm_lead,pruned\n";
    writeFile(fs::path(dir) / "log.csv", head);
    writeFile(fs::path(dir) / "lineage.csv", "id,parent,born,tier,edits\n");
    return true;
}

bool runLoad(const std::string& dir, EvolveSettings& s, int& nextGen, int& nextId, Genome& champion,
             std::string& err, int* prunedId) {
    if (!loadSettingsFile((fs::path(dir) / "settings.cfg").string(), s, err)) return false;
    std::ifstream st(fs::path(dir) / "state.txt");
    if (!st) { err = "no state.txt in " + dir; return false; }
    std::string key, origin = "clone";
    int cid = 0, parent = -1, born = 0, pid = -1;
    nextGen = nextId = -1;
    while (st >> key) {
        if (key == "next_generation") st >> nextGen;
        else if (key == "next_id") st >> nextId;
        else if (key == "champion_id") st >> cid;
        else if (key == "champion_parent") st >> parent;
        else if (key == "champion_born") st >> born;
        else if (key == "champion_tier") st >> origin;
        else if (key == "pruned_id") st >> pid;
        else { std::string skip; std::getline(st, skip); }
    }
    if (nextGen < 0 || nextId < 0) { err = "state.txt is incomplete"; return false; }
    std::ifstream cf(fs::path(dir) / "champion.gb", std::ios::binary);
    if (!cf) { err = "no champion.gb in " + dir; return false; }
    std::stringstream ss;
    ss << cf.rdbuf();
    if (!makeGenome(ss.str(), champion, err)) { err = "champion.gb " + err; return false; }
    champion.id = cid;
    champion.parent = parent;
    champion.born = born;
    champion.origin = tierFromName(origin);
    champion.edits = parent < 0 ? "ancestor" : "(see champions/)";
    if (prunedId) *prunedId = pid;
    return true;
}

void runRecord(const std::string& dir, const Evolver& ev, const GenerationResult& r) {
    const fs::path d(dir);
    const int rounds = std::max(1, ev.settings().rounds);
    const Genome& champ = ev.champion();
    char buf[96];

    // log.csv
    {
        std::ofstream f(d / "log.csv", std::ios::app);
        f << r.gen << "," << champ.id << "," << (r.changed ? 1 : 0) << "," << r.winner;
        for (int i = 0; i < 4; ++i) {
            std::snprintf(buf, sizeof buf, "%.4f", r.slots[i].points / rounds);
            f << "," << ev.label(i) << "," << buf << "," << r.slots[i].wins << "," << r.slots[i].kills;
        }
        std::snprintf(buf, sizeof buf, "%.1f", r.avgTicks);
        f << "," << buf << "," << countStatements(champ.ast) << ",";
        if (r.bench >= 0) { std::snprintf(buf, sizeof buf, "%.4f", r.bench); f << buf; }
        for (int i = 0; i < 4; ++i) {
            f << ",";
            if (r.outsiderRounds > 0) {
                std::snprintf(buf, sizeof buf, "%.4f", r.slots[i].outPoints / r.outsiderRounds);
                f << buf;
            }
        }
        f << "," << r.confirmSlot << "," << (r.confirmSlot < 0 ? "" : r.confirmed ? "1" : "0") << ",";
        if (r.confirmSlot >= 0) { std::snprintf(buf, sizeof buf, "%.4f", r.confirmLead); f << buf; }
        f << "," << r.pruned << "\n";
    }
    // lineage.csv: every genome that fought for the first time this generation
    {
        std::ofstream f(d / "lineage.csv", std::ios::app);
        for (int i = (r.gen == 0 ? 0 : 1); i < 4; ++i) {
            const Genome& g = ev.contestants()[i];
            f << g.id << "," << g.parent << "," << g.born << ","
              << (g.edits == "ancestor" ? "ancestor" : tierName(g.origin)) << "," << csvQuote(g.edits) << "\n";
        }
        if (r.pruned > 0)
            f << champ.id << "," << champ.parent << "," << champ.born << ",prune," << csvQuote(champ.edits) << "\n";
    }
    // champion files
    std::snprintf(buf, sizeof buf, "%.3f points per round in generation %d", r.slots[r.winner].points / rounds, r.gen);
    if (r.pruned > 0) {
        if (r.changed) { // the takeover itself, before its dead code was removed
            const Genome& w = ev.contestants()[r.winner];
            writeFile(d / "champions" / ("gen_" + pad6(r.gen) + "_id_" + std::to_string(w.id) + ".gb"),
                      championFile(w, buf));
        }
        std::snprintf(buf, sizeof buf, "pruned %d dead statements in generation %d (behaviour unchanged)", r.pruned,
                      r.gen);
    }
    if (r.changed || r.gen == 0 || r.pruned > 0)
        writeFile(d / "champions" / ("gen_" + pad6(r.gen) + "_id_" + std::to_string(champ.id) + ".gb"),
                  championFile(champ, buf));
    writeFile(d / "champion.gb", championFile(champ, buf));
    // state last, so a crash mid-write leaves the previous consistent state
    std::string st = "next_generation " + std::to_string(ev.nextGeneration()) + "\nnext_id " +
                     std::to_string(ev.nextId()) + "\nchampion_id " + std::to_string(champ.id) +
                     "\nchampion_parent " + std::to_string(champ.parent) + "\nchampion_born " +
                     std::to_string(champ.born) + "\nchampion_tier " +
                     (champ.parent < 0 ? "ancestor" : tierName(champ.origin)) + "\npruned_id " +
                     std::to_string(ev.prunedId()) + "\n";
    writeFile(d / "state.tmp", st);
    std::error_code ec;
    fs::rename(d / "state.tmp", d / "state.txt", ec);
    if (ec) writeFile(d / "state.txt", st);

    if (ev.settings().replayEvery > 0 && r.gen % ev.settings().replayEvery == 0) {
        fs::create_directories(d / "replays", ec);
        writeFile(d / "replays" / ("gen_" + pad6(r.gen) + ".json"), ev.replayJson(0));
    }
}

} // namespace gb
