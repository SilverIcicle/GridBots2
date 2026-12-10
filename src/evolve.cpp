#include "evolve.hpp"
#include "replay.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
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
    const auto rk = a.ranks();
    const auto pts = scoreBattle(a, s.weights, rk);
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

// Everything a battle decided, folded into one number plus periodic tick checkpoints so
// candidates that diverge early abort without running the whole battle (100% deterministic).
struct RefBattle {
    uint64_t finalHash = 0;
    std::vector<uint64_t> cp;
};

constexpr int kFpCheckpointMask = 31; // checkpoint every 32 ticks

inline uint64_t foldTick(uint64_t h, const Arena& a) {
    for (const Robot& r : a.robots())
        h = mix64(h ^ ((uint64_t)(r.x & 0xFFFF) | (uint64_t)(r.y & 0xFFFF) << 16 | (uint64_t)r.dir << 32 |
                       (uint64_t)(r.energy & 0xFFFFF) << 34 | (uint64_t)r.act.kind << 56) ^
                 mix64((uint64_t)(uint32_t)r.act.a << 32 | (uint32_t)r.act.b));
    return h;
}

inline uint64_t foldEnd(uint64_t h, const Arena& a) {
    h = mix64(h ^ (uint64_t)a.tickCount());
    for (const Robot& r : a.robots()) {
        const int64_t f[] = {r.x, r.y, r.dir, r.energy, r.alive, r.kills, r.deathTick,
                             r.damageDealt, r.damageTaken, r.strikes, r.refuels};
        for (int64_t v : f) h = mix64(h ^ (uint64_t)v);
    }
    return h;
}

RefBattle battleFingerprintRef(const EvolveSettings& s, const std::array<const Program*, 4>& progs, uint64_t roundSeed) {
    int order[4];
    slotOrder(roundSeed, order);
    std::vector<const Program*> p(4);
    for (int i = 0; i < 4; ++i) p[i] = progs[order[i]];
    Arena a(s.rules, p, roundSeed);
    RefBattle ref;
    uint64_t h = 0;
    while (!a.over()) {
        a.tick();
        h = foldTick(h, a);
        if ((a.tickCount() & kFpCheckpointMask) == 0) ref.cp.push_back(h);
    }
    ref.finalHash = foldEnd(h, a);
    return ref;
}

bool battleMatchesRef(const EvolveSettings& s, const std::array<const Program*, 4>& progs, uint64_t roundSeed,
                      const RefBattle& ref) {
    int order[4];
    slotOrder(roundSeed, order);
    std::vector<const Program*> p(4);
    for (int i = 0; i < 4; ++i) p[i] = progs[order[i]];
    Arena a(s.rules, p, roundSeed);
    uint64_t h = 0;
    size_t ci = 0;
    while (!a.over()) {
        a.tick();
        h = foldTick(h, a);
        if ((a.tickCount() & kFpCheckpointMask) == 0) {
            if (ci >= ref.cp.size() || h != ref.cp[ci++]) return false;
        }
    }
    return ci == ref.cp.size() && foldEnd(h, a) == ref.finalHash;
}

std::atomic<void (*)()> gThreadStartHook{nullptr};

// Persistent thread pool: avoids OS thread creation overhead per batch and keeps
// thread_local maze caches warm across generations and prune tests.
class ThreadPool {
public:
    ~ThreadPool() {
        {
            std::lock_guard<std::mutex> lk(mx_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& th : workers_) if (th.joinable()) th.join();
    }

    void run(int n, int threads, const std::function<void(int)>& fn) {
        if (n <= 0) return;
        int t = threads > 0 ? threads : defaultThreads();
        t = std::max(1, std::min(t, n));
        if (t <= 1) {
            for (int i = 0; i < n; ++i) fn(i);
            return;
        }
        std::lock_guard<std::mutex> dlk(dispatchMx_);
        const int wantWorkers = t - 1;
        {
            std::lock_guard<std::mutex> lk(mx_);
            while ((int)workers_.size() < wantWorkers) {
                const int idx = (int)workers_.size();
                workers_.emplace_back([this, idx] { workerLoop(idx); });
            }
            curFn_ = &fn;
            curN_ = n;
            activeWorkers_ = wantWorkers;
            nextIdx_.store(0, std::memory_order_relaxed);
            doneWorkers_ = 0;
            ++epoch_;
        }
        cv_.notify_all();
        for (int i; (i = nextIdx_.fetch_add(1, std::memory_order_relaxed)) < n;) fn(i);
        {
            std::unique_lock<std::mutex> lk(mx_);
            doneCv_.wait(lk, [&] { return doneWorkers_ == activeWorkers_; });
            curFn_ = nullptr;
        }
    }

private:
    void workerLoop(int idx) {
        void (*appliedHook)() = nullptr;
        uint64_t seenEpoch = 0;
        for (;;) {
            const std::function<void(int)>* fn = nullptr;
            int n = 0;
            {
                std::unique_lock<std::mutex> lk(mx_);
                cv_.wait(lk, [&] { return stop_ || (epoch_ != seenEpoch && idx < activeWorkers_); });
                if (stop_) return;
                seenEpoch = epoch_;
                fn = curFn_;
                n = curN_;
            }
            if (auto hook = gThreadStartHook.load(std::memory_order_relaxed); hook && hook != appliedHook) {
                hook();
                appliedHook = hook;
            }
            for (int i; (i = nextIdx_.fetch_add(1, std::memory_order_relaxed)) < n;) (*fn)(i);
            {
                std::lock_guard<std::mutex> lk(mx_);
                if (++doneWorkers_ == activeWorkers_) doneCv_.notify_one();
            }
        }
    }

    std::mutex dispatchMx_;
    std::mutex mx_;
    std::condition_variable cv_, doneCv_;
    std::vector<std::thread> workers_;
    const std::function<void(int)>* curFn_ = nullptr;
    int curN_ = 0, activeWorkers_ = 0, doneWorkers_ = 0;
    uint64_t epoch_ = 0;
    bool stop_ = false;
    std::atomic<int> nextIdx_{0};
};

void parallelFor(int n, int threads, const std::function<void(int)>& fn) {
    static ThreadPool pool;
    pool.run(n, threads, fn);
}

// All battles that score one generation (or its confirmation).
//   family rounds:   the four contestants fight each other
//   gauntlet rounds: each contestant alone against the three outsiders, same seed
struct Eval {
    std::vector<RoundOut> fam;
    std::vector<std::array<double, 4>> gau;
};

using GauntletLine = std::array<const Program*, 3>; // the three opponents of one gauntlet round

Eval evaluate(const EvolveSettings& s, const std::array<const Program*, 4>& progs, uint64_t famBase, int famN,
              uint64_t gauBase, int gauN, const std::vector<GauntletLine>& lines, const std::array<bool, 4>& needGau) {
    Eval e;
    e.fam.resize(famN);
    e.gau.assign(gauN, {0, 0, 0, 0});
    // Schedule heavier gauntlet tasks (up to 4 battles each) before single-battle family tasks
    // for smoother load balancing across threads while preserving per-seed maze cache locality.
    parallelFor(gauN + famN, s.threads, [&](int t) {
        if (t < gauN) {
            const int r = t;
            for (int i = 0; i < 4; ++i) {
                if (!needGau[i]) continue;
                const std::array<const Program*, 4> line = {progs[i], lines[r][0], lines[r][1], lines[r][2]};
                e.gau[r][i] = playRound(s, line, deriveSeed(gauBase, SS_OUTSIDER, (uint64_t)r)).pts[0];
            }
            return;
        }
        const int r = t - gauN;
        e.fam[r] = playRound(s, progs, deriveSeed(famBase, SS_ROUND, (uint64_t)r));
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

void setWorkerThreadHook(void (*fn)()) { gThreadStartHook.store(fn, std::memory_order_relaxed); }

const char* builtinBot(const std::string& n) {
    if (n == "hunter") return kBenchSources[0];
    if (n == "scavenger") return kBenchSources[1];
    if (n == "camper") return kBenchSources[2];
    if (n == "wanderer") return kWandererSource;
    return nullptr;
}

static std::vector<std::string>& botDirs() {
    static std::vector<std::string> d;
    return d;
}
void addBotSearchDir(const std::string& dir) {
    for (auto& x : botDirs()) if (x == dir) return;
    botDirs().push_back(dir);
}

namespace {
// Reads `n` as given, as n.gb, then as <dir>/n and <dir>/n.gb for each search folder.
bool readBotFile(const std::string& n, std::string& src) {
    std::vector<std::filesystem::path> tries = {n};
    auto endsGb = [](const std::string& s) {
        if (s.size() < 3) return false;
        const char a = (char)std::tolower((unsigned char)s[s.size() - 2]);
        const char b = (char)std::tolower((unsigned char)s[s.size() - 1]);
        return s[s.size() - 3] == '.' && a == 'g' && b == 'b';
    };
    const bool hasGb = endsGb(n);
    if (!hasGb) tries.push_back(n + ".gb");
    for (auto& d : botDirs()) {
        tries.push_back(std::filesystem::path(d) / n);
        if (!hasGb) tries.push_back(std::filesystem::path(d) / (n + ".gb"));
    }
    for (auto& t : tries) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(t, ec)) continue;
        std::ifstream f(t, std::ios::binary);
        if (!f) continue;
        std::stringstream ss;
        ss << f.rdbuf();
        src = ss.str();
        return true;
    }
    return false;
}

// Three opponents from "name, name, file.gb" (1 to 3 entries; one name fills all seats).
// Returns an error message, or "" on success.
std::string loadBotList(const std::string& what, const std::string& list, std::vector<Program>& out) {
    out.clear();
    std::vector<std::string> names;
    std::stringstream ss(list);
    for (std::string part; std::getline(ss, part, ',');) {
        const size_t a = part.find_first_not_of(" \t"), b = part.find_last_not_of(" \t");
        if (a != std::string::npos) names.push_back(part.substr(a, b - a + 1));
    }
    if (names.empty() || names.size() > 3) return what + " needs 1 to 3 bot names or files";
    std::vector<Program> progs;
    for (const std::string& n : names) {
        std::string src;
        if (const char* b = builtinBot(n)) src = b;
        else if (!readBotFile(n, src))
            return what + " '" + n + "' is not a sample bot or a readable file";
        Program p;
        CompileError e;
        if (!compile(src, p, e)) return what + " '" + n + "' line " + std::to_string(e.line) + ": " + e.message;
        progs.push_back(std::move(p));
    }
    for (int i = 0; i < 3; ++i) out.push_back(progs[i % progs.size()]);
    return "";
}
} // namespace

std::string checkBotList(const std::string& what, const std::string& list) {
    std::vector<Program> tmp;
    return loadBotList(what, list, tmp);
}

Evolver::Evolver(const EvolveSettings& s) : s_(s) { loadOutsiders(); }

void Evolver::setSettings(const EvolveSettings& s) {
    const uint64_t keepSeed = s_.seed;
    const bool reload = s.outsider != s_.outsider || s.holdout != s_.holdout;
    const bool thin = s.archiveSize != s_.archiveSize;
    s_ = s;
    s_.seed = keepSeed;
    if (reload || outsiders_.size() != 3 || (!s_.holdout.empty() && holdout_.size() != 3)) loadOutsiders();
    if (thin) thinArchive();
}

void Evolver::loadOutsiders() {
    outsiderErr_ = loadBotList("outsider", s_.outsider, outsiders_);
    if (!outsiderErr_.empty()) outsiders_.clear();
    holdoutErr_ = loadBotList("holdout", s_.holdout, holdout_);
    if (!holdoutErr_.empty()) holdout_.clear();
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

void Evolver::breed(GenerationResult& res) {
    slots_[0] = champion_;
    neutral_ = {false, false, false, false};

    // Neutral filter: fingerprints of the champion itself on this generation's test battles.
    // Even rounds: against three copies of the champion; odd rounds: against the outsiders.
    const int nr = std::max(0, s_.neutralRounds);
    const uint64_t nbase = deriveSeed(s_.seed, SS_NEUTRAL, (uint64_t)gen_);
    const bool gauntlet = outsidersOn();
    auto lineup = [&](const Program* p, int r) -> std::array<const Program*, 4> {
        if (gauntlet && (r & 1)) return {p, &outsiders_[0], &outsiders_[1], &outsiders_[2]};
        return {p, &champion_.prog, &champion_.prog, &champion_.prog};
    };
    std::vector<RefBattle> ref;
    if (nr > 0 && pendingAncestors_.size() < 3) {
        ref.resize(nr);
        parallelFor(nr, s_.threads, [&](int r) {
            ref[r] = battleFingerprintRef(s_, lineup(&champion_.prog, r), deriveSeed(nbase, SS_ROUND, (uint64_t)r));
        });
    }
    auto identical = [&](const Program& p) {
        // Fast-reject sequentially on round 0 (and round 1 for gauntlet) before waking worker threads.
        const int probe = std::min(nr, gauntlet ? 2 : 1);
        for (int r = 0; r < probe; ++r)
            if (!battleMatchesRef(s_, lineup(&p, r), deriveSeed(nbase, SS_ROUND, (uint64_t)r), ref[r])) return false;
        if (probe >= nr) return true;
        std::atomic<bool> differs{false};
        parallelFor(nr - probe, s_.threads, [&](int idx) {
            if (differs.load(std::memory_order_relaxed)) return;
            const int r = idx + probe;
            if (!battleMatchesRef(s_, lineup(&p, r), deriveSeed(nbase, SS_ROUND, (uint64_t)r), ref[r]))
                differs.store(true, std::memory_order_relaxed);
        });
        return !differs.load(std::memory_order_relaxed);
    };

    const MutateLimits lim = mutateLimitsFor(s_);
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
        std::string edits;
        // Fall back to a neighbouring tier when a script has nothing to edit
        // at the requested scale (e.g. no numbers for a micro tweak).
        const Tier tryOrder[3][3] = {{Tier::Micro, Tier::Local, Tier::Macro},
                                     {Tier::Local, Tier::Macro, Tier::Micro},
                                     {Tier::Macro, Tier::Local, Tier::Micro}};
        for (int attempt = 0;; ++attempt) {
            got = Tier::Clone;
            edits = "clone (no valid mutation found)";
            for (Tier t : tryOrder[(int)want - 1]) {
                std::string sum;
                if (mutate(champion_.ast, t, rng, lim, child.ast, sum, &child.prog)) {
                    got = t;
                    edits = sum;
                    break;
                }
            }
            if (got == Tier::Clone) {
                child.ast = champion_.ast;
                child.prog = champion_.prog;
            }
            if (nr == 0 || ref.empty()) break;
            if (!identical(child.prog)) break;
            if (attempt >= std::max(0, s_.neutralRetries)) { // still a copy: it fights but cannot win
                neutral_[k] = true;
                ++res.neutralBarred;
                edits += " (behaves like the parent)";
                break;
            }
            ++res.neutralRemutated;
        }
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
    GenerationResult res;
    breed(res);
    const int rounds = std::max(1, s_.rounds);
    const bool gauntlet = outsidersOn();
    const int gauN = gauntlet ? s_.outsiderRounds : 0;
    const double w = gauntlet ? s_.outsiderWeight : 0.0;
    std::array<const Program*, 4> progs;
    for (int i = 0; i < 4; ++i) progs[i] = &slots_[i].prog;

    // Family round seeds are unchanged from earlier versions (roundSetup relies on them).
    const uint64_t genSeed = deriveSeed(s_.seed, SS_ROUND, (uint64_t)gen_);
    // Gauntlet opponents per round: the outsider bots, with the first `outsider_past`
    // seats given to randomly drawn archived champions (never the current champion).
    std::vector<int> pool;
    for (size_t a = 0; a < archive_.size(); ++a)
        if (archive_[a].g.id != champion_.id) pool.push_back((int)a);
    const int pastSeats = pool.empty() ? 0 : std::clamp(s_.outsiderPast, 0, 3);
    auto gauLines = [&](uint64_t base, int n) {
        std::vector<GauntletLine> L(n);
        for (int r = 0; r < n; ++r) {
            Rng rng(deriveSeed(base, SS_PAST, (uint64_t)r));
            for (int j = 0; j < 3; ++j)
                L[r][j] = j < pastSeats ? &archive_[pool[rng.below((int)pool.size())]].g.prog : &outsiders_[j];
        }
        return L;
    };
    const uint64_t gauBase = deriveSeed(s_.seed, SS_OUTSIDER, (uint64_t)gen_);
    const Eval ev = evaluate(s_, progs, genSeed, rounds, gauBase, gauN, gauLines(gauBase, gauN),
                             {true, true, true, true});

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
        if (!neutral_[i] && c.lead > s_.margin && c.lead > s_.confidence * c.leadSE) qualified.push_back(i);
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
        const int cg = gauN > 0 ? std::max(gauN >= 2 ? 2 : 1, (int)std::lround((double)gauN * cf / rounds)) : 0;
        std::array<bool, 4> need = {true, false, false, false};
        for (int i : qualified) need[i] = true;
        const uint64_t cbase = deriveSeed(s_.seed, SS_CONFIRM, (uint64_t)gen_);
        const Eval ce = evaluate(s_, progs, cbase, cf, cbase, cg, gauLines(cbase, cg), need);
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
    if (s_.benchEvery > 0 && gen_ % s_.benchEvery == 0) {
        res.bench = benchmark(champion_);
        res.hasBench = true;
    }
    if (s_.holdoutEvery > 0 && gen_ % s_.holdoutEvery == 0 && !holdout_.empty()) {
        res.holdout = holdoutScore(champion_);
        res.hasHoldout = true;
        if (!hasBest_ || res.holdout > bestHoldout_) {
            best_ = champion_;
            hasBest_ = true;
            bestHoldout_ = res.holdout;
            bestGen_ = gen_;
            res.newBest = true;
        }
    }
    if (s_.historyEvery > 0 && gen_ % s_.historyEvery == 0) historyCheck(res);
    if (s_.archiveEvery > 0 && gen_ % s_.archiveEvery == 0) {
        bool have = false;
        for (auto& a : archive_) have = have || a.g.id == champion_.id;
        if (!have) {
            archive_.push_back({champion_, gen_});
            thinArchive();
            res.archived = true;
        }
    }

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
    std::vector<RefBattle> ref(n);
    parallelFor(n, s_.threads, [&](int r) {
        ref[r] = battleFingerprintRef(s_, lineup(&orig, r), deriveSeed(base, SS_ROUND, (uint64_t)r));
    });

    Block cur = champion_.ast;
    Program curProg = champion_.prog;
    std::string notes;
    int removed = 0, tests = 0;
    const int maxTests = 600; // safety cap; a 40-statement script needs far fewer
    const int probe = std::min(n, gauntlet ? 2 : 1);
    for (bool progress = true; progress && tests < maxTests;) {
        progress = false;
        for (Simplification& c : simplifications(cur)) {
            if (++tests > maxTests) break;
            const Program& p = c.prog;
            bool diff = false;
            for (int r = 0; r < probe; ++r) {
                if (!battleMatchesRef(s_, lineup(&p, r), deriveSeed(base, SS_ROUND, (uint64_t)r), ref[r])) {
                    diff = true;
                    break;
                }
            }
            if (!diff && probe < n) {
                std::atomic<bool> differs{false};
                parallelFor(n - probe, s_.threads, [&](int idx) {
                    if (differs.load(std::memory_order_relaxed)) return;
                    const int r = idx + probe;
                    if (!battleMatchesRef(s_, lineup(&p, r), deriveSeed(base, SS_ROUND, (uint64_t)r), ref[r]))
                        differs.store(true, std::memory_order_relaxed);
                });
                diff = differs.load(std::memory_order_relaxed);
            }
            if (diff) continue;
            cur = std::move(c.ast);
            curProg = std::move(c.prog);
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
    g.prog = std::move(curProg);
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

double Evolver::holdoutScore(const Genome& g) const {
    if (holdout_.size() < 3) return 0.0;
    const int rounds = std::max(1, s_.holdoutRounds);
    std::array<const Program*, 4> progs = {&g.prog, &holdout_[0], &holdout_[1], &holdout_[2]};
    std::vector<double> pts(rounds);
    parallelFor(rounds, s_.threads, [&](int r) {
        pts[r] = playRound(s_, progs, deriveSeed(s_.seed, SS_HOLDOUT, (uint64_t)r)).pts[0];
    });
    double sum = 0;
    for (double p : pts) sum += p;
    return sum / rounds;
}

void Evolver::setBest(const Genome& g, double holdout, int gen) {
    best_ = g;
    hasBest_ = true;
    bestHoldout_ = holdout;
    bestGen_ = gen;
}

void Evolver::setArchive(std::vector<ArchiveEntry> a) {
    std::stable_sort(a.begin(), a.end(), [](const ArchiveEntry& x, const ArchiveEntry& y) { return x.gen < y.gen; });
    archive_ = std::move(a);
    thinArchive();
}

// Drops entries until archive_size remain, always the one whose neighbours are closest
// together, so the oldest and newest stay and the rest stay spread out.
void Evolver::thinArchive() {
    const size_t cap = (size_t)std::max(2, s_.archiveSize);
    while (archive_.size() > cap) {
        size_t best = 1;
        int gap = INT32_MAX;
        for (size_t i = 1; i + 1 < archive_.size(); ++i) {
            const int g = archive_[i + 1].gen - archive_[i - 1].gen;
            if (g < gap) { gap = g; best = i; }
        }
        archive_.erase(archive_.begin() + (std::ptrdiff_t)best);
    }
}

void Evolver::historyCheck(GenerationResult& res) const {
    std::vector<const ArchiveEntry*> olds;
    for (auto& a : archive_)
        if (a.g.id != champion_.id) olds.push_back(&a);
    if (olds.empty()) return;
    const int n = std::max(2, s_.historyRounds);
    EvolveSettings keySettings = s_;
    keySettings.threads = 0;
    const std::string baseKey = settingsText(keySettings);
    if (histBaseKey_ != baseKey) {
        histBase_.clear();
        histBaseKey_ = baseKey;
    }
    // Precompute any missing {o, o, o, o} baseline scores (constant for a given archive entry + settings).
    std::vector<const ArchiveEntry*> missing;
    for (const ArchiveEntry* a : olds)
        if (!histBase_.count(a->g.id)) missing.push_back(a);
    if (!missing.empty()) {
        std::vector<double> basePts(missing.size() * n);
        parallelFor((int)basePts.size(), s_.threads, [&](int t) {
            const Program* o = &missing[t / n]->g.prog;
            const uint64_t seed = deriveSeed(s_.seed, SS_HISTORY, (uint64_t)(t % n));
            basePts[t] = playRound(s_, {o, o, o, o}, seed).pts[0];
        });
        for (size_t k = 0; k < missing.size(); ++k)
            histBase_[missing[k]->g.id].assign(basePts.begin() + (std::ptrdiff_t)(k * n),
                                               basePts.begin() + (std::ptrdiff_t)((k + 1) * n));
    }
    std::vector<double> diff(olds.size() * n);
    parallelFor((int)diff.size(), s_.threads, [&](int t) {
        const ArchiveEntry* ae = olds[t / n];
        const Program* o = &ae->g.prog;
        const int r = t % n;
        const uint64_t seed = deriveSeed(s_.seed, SS_HISTORY, (uint64_t)r);
        const double mine = playRound(s_, {&champion_.prog, o, o, o}, seed).pts[0];
        diff[t] = mine - histBase_.at(ae->g.id)[r];
    });
    for (size_t k = 0; k < olds.size(); ++k) {
        double sum = 0, sq = 0;
        for (int r = 0; r < n; ++r) {
            const double d = diff[k * n + r];
            sum += d;
            sq += d * d;
        }
        const double mean = sum / n, var = std::max(0.0, (sq - n * mean * mean) / (n - 1));
        res.history.push_back({olds[k]->g.id, olds[k]->gen, mean, std::sqrt(var / n)});
    }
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

bool writeFileDirect(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
    f.close();
    return !f.fail();
}

// Writes to a .tmp file and renames it over the target, so a crash (or a sync tool holding
// the file) never leaves a half-written file behind. Falls back to a direct write when the
// rename is refused.
bool writeFile(const fs::path& p, const std::string& text) {
    fs::path tmp = p;
    tmp += ".tmp";
    std::error_code ec;
    if (writeFileDirect(tmp, text)) {
        fs::rename(tmp, p, ec);
        if (!ec) return true;
    }
    fs::remove(tmp, ec);
    return writeFileDirect(p, text);
}

// archive/ mirrors the evolver's archive: one file per entry, named by the generation
// it was archived in.
// Files are written before state.txt and stale ones are removed only after it, so a crash
// in between leaves every file the saved state needs. state.txt lists the members.
fs::path archiveFileName(const ArchiveEntry& a) {
    return "gen_" + pad6(a.gen) + "_id_" + std::to_string(a.g.id) + ".gb";
}
void writeArchiveFiles(const fs::path& d, const std::vector<ArchiveEntry>& archive) {
    std::error_code ec;
    const fs::path dir = d / "archive";
    fs::create_directories(dir, ec);
    for (auto& a : archive)
        writeFile(dir / archiveFileName(a), championFile(a.g, "archived in generation " + std::to_string(a.gen)));
}
void removeStaleArchiveFiles(const fs::path& d, const std::vector<ArchiveEntry>& archive) {
    std::set<fs::path> keep;
    for (auto& a : archive) keep.insert(archiveFileName(a));
    std::error_code ec;
    std::vector<fs::path> stale;
    for (auto& e : fs::directory_iterator(d / "archive", ec))
        if (e.path().extension() == ".gb" && !keep.count(e.path().filename())) stale.push_back(e.path());
    for (auto& p : stale) fs::remove(p, ec);
}
std::string archiveStateValue(const std::vector<ArchiveEntry>& archive) {
    if (archive.empty()) return "-";
    std::string v;
    for (auto& a : archive) v += (v.empty() ? "" : ",") + std::to_string(a.gen) + ":" + std::to_string(a.g.id);
    return v;
}

// gen_000123_id_456.gb -> (123, 456)
bool parseSnapshotName(const fs::path& p, int& gen, int& id) {
    if (p.extension() != ".gb") return false;
    const std::string s = p.stem().string();
    if (s.rfind("gen_", 0) != 0) return false;
    char* e1 = nullptr;
    const long g = std::strtol(s.c_str() + 4, &e1, 10);
    if (e1 == s.c_str() + 4 || std::strncmp(e1, "_id_", 4) != 0) return false;
    char* e2 = nullptr;
    const long i = std::strtol(e1 + 4, &e2, 10);
    if (e2 == e1 + 4 || *e2 != '\0') return false;
    gen = (int)g;
    id = (int)i;
    return true;
}

Tier tierFromName(const std::string& n) {
    if (n == "micro") return Tier::Micro;
    if (n == "local") return Tier::Local;
    if (n == "macro") return Tier::Macro;
    if (n == "prune") return Tier::Prune;
    return Tier::Clone;
}

bool readFileStrict(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream t;
    t << f.rdbuf();
    out = t.str();
    return true;
}

std::string readAll(const fs::path& p) {
    std::string out;
    readFileStrict(p, out);
    return out;
}

// Every value in state.txt by key ("" when missing).
std::map<std::string, std::string> readState(const fs::path& d) {
    std::map<std::string, std::string> m;
    std::ifstream st(d / "state.txt");
    std::string key, value;
    while (st >> key && std::getline(st, value)) {
        const size_t a = value.find_first_not_of(" \t");
        m[key] = a == std::string::npos ? "" : value.substr(a);
    }
    return m;
}

// A generation that crashed before state.txt was written may have appended rows already.
// They are cut off here (rows are in increasing key order: generation, or id for lineage),
// along with a last line that never got its newline.
void trimTail(const fs::path& p, long long limit) {
    std::error_code ec;
    if (!fs::exists(p, ec)) return;
    const std::string s = readAll(p);
    size_t pos = s.find('\n');
    if (pos == std::string::npos) return; // header only
    ++pos;
    size_t cut = std::string::npos;
    while (pos < s.size()) {
        const size_t nl = s.find('\n', pos);
        if (nl == std::string::npos) { cut = pos; break; }
        char* end = nullptr;
        const long long key = std::strtoll(s.c_str() + pos, &end, 10);
        if (end == s.c_str() + pos || *end != ',' || key >= limit) { cut = pos; break; }
        pos = nl + 1;
    }
    if (cut != std::string::npos) fs::resize_file(p, cut, ec);
}

struct LineageRow {
    int parent = -1, born = 0;
    std::string tier, edits;
};

// lineage.csv rows for the given ids: id,parent,born,tier,"edits"
std::map<int, LineageRow> readLineage(const fs::path& p, const std::set<int>& ids) {
    std::map<int, LineageRow> out;
    if (ids.empty()) return out;
    std::ifstream f(p, std::ios::binary);
    std::string line;
    std::getline(f, line);
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        char* end = nullptr;
        const long id = std::strtol(line.c_str(), &end, 10);
        if (end == line.c_str() || *end != ',' || !ids.count((int)id)) continue;
        size_t c1 = (size_t)(end - line.c_str());
        size_t c2 = line.find(',', c1 + 1);
        if (c2 == std::string::npos) continue;
        size_t c3 = line.find(',', c2 + 1);
        if (c3 == std::string::npos) continue;
        size_t c4 = line.find(',', c3 + 1);
        if (c4 == std::string::npos) continue;
        LineageRow r;
        r.parent = std::atoi(line.c_str() + c1 + 1);
        r.born = std::atoi(line.c_str() + c2 + 1);
        r.tier = line.substr(c3 + 1, c4 - c3 - 1);
        std::string e = line.substr(c4 + 1);
        if (e.size() >= 2 && e.front() == '"' && e.back() == '"') e = e.substr(1, e.size() - 2);
        for (size_t i = 0; (i = e.find("\"\"", i)) != std::string::npos; ++i) e.erase(i, 1);
        r.edits = e;
        out[(int)id] = r; // the last row wins
    }
    return out;
}

void applyLineage(Genome& g, const LineageRow& r) {
    g.parent = r.parent;
    g.born = r.born;
    g.origin = r.tier == "ancestor" ? Tier::Clone : tierFromName(r.tier);
    g.edits = r.edits;
}

// "# GridBots champion #N" on the first line, or -1.
int headerId(const std::string& text) {
    static const char kPref[] = "# GridBots champion #";
    if (text.rfind(kPref, 0) != 0) return -1;
    char* end = nullptr;
    const long id = std::strtol(text.c_str() + sizeof(kPref) - 1, &end, 10);
    return end == text.c_str() + sizeof(kPref) - 1 ? -1 : (int)id;
}

// The champion with this id from champions/ (every champion is saved there).
bool championFromFiles(const fs::path& d, int id, Genome& g) {
    std::error_code ec;
    fs::path found;
    int foundGen = -1;
    for (auto& e : fs::directory_iterator(d / "champions", ec)) {
        int gen, fid;
        if (parseSnapshotName(e.path(), gen, fid) && fid == id && gen > foundGen) {
            found = e.path();
            foundGen = gen;
        }
    }
    if (foundGen < 0) return false;
    std::string err;
    if (!makeGenome(readAll(found), g, err)) return false;
    g.id = id;
    return true;
}

// Identifies the settings a run is using (threads excluded: they never change results).
std::string settingsFingerprint(EvolveSettings s) {
    s.threads = 0;
    std::string text = settingsText(s);
    // With building off its settings change nothing, so leave them out: runs from before
    // building existed keep the fingerprint they saved.
    if (s.rules.buildCost == 0) {
        const size_t k = text.find("\n# building:");
        if (k != std::string::npos) text.erase(k);
    }
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : text) h = (h ^ c) * 1099511628211ULL;
    char b[20];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
    return b;
}

// settings_history.txt: every set of settings a run has used, each under a
// "# from generation N: why" line. Skipped when the newest entry already matches.
void appendSettingsHistory(const fs::path& d, int gen, const std::string& why, EvolveSettings s) {
    s.threads = 0;
    const std::string text = settingsText(s);
    const std::string old = readAll(d / "settings_history.txt");
    const size_t last = old.rfind("# from generation ");
    if (last != std::string::npos) {
        const size_t body = old.find('\n', last);
        if (body != std::string::npos && old.substr(body + 1) == text + "\n") return; // already the newest entry
    }
    std::ofstream f(d / "settings_history.txt", std::ios::app | std::ios::binary);
    f << "# from generation " << gen << ": " << why << "\n" << text << "\n";
}

} // namespace

bool runCreate(const std::string& dir, const EvolveSettings& s, std::string& err) {
    std::error_code ec;
    if (fs::exists(fs::path(dir) / "state.txt", ec)) {
        err = dir + " already holds a run; use --resume " + dir + " to continue it or pick another --out";
        return false;
    }
    fs::create_directories(fs::path(dir) / "champions", ec);
    if (ec) { err = "cannot create " + dir + ": " + ec.message(); return false; }
    std::string head = "generation,champion_id,changed,winner_slot";
    for (int i = 0; i < 4; ++i) {
        std::string p = "slot" + std::to_string(i);
        head += "," + p + "_label," + p + "_ppr," + p + "_wins," + p + "_kills";
    }
    head += ",avg_ticks,champion_statements,bench_ppr";
    head += ",slot0_out_ppr,slot1_out_ppr,slot2_out_ppr,slot3_out_ppr,confirm_slot,confirmed,confirm_lead,pruned\n";
    if (!writeFile(fs::path(dir) / "settings.cfg", settingsText(s)) ||
        !writeFile(fs::path(dir) / "log.csv", head) ||
        !writeFile(fs::path(dir) / "lineage.csv", "id,parent,born,tier,edits\n")) {
        err = "cannot write run files in " + dir;
        return false;
    }
    appendSettingsHistory(fs::path(dir), 0, "new run", s);
    return true;
}

bool runLoad(const std::string& dir, EvolveSettings& s, int& nextGen, int& nextId, Genome& champion,
             std::string& err, int* prunedId) {
    s.rules.buildCost = 0; // a run saved before building existed has no build_cost line: building was off
    if (!loadSettingsFile((fs::path(dir) / "settings.cfg").string(), s, err)) return false;
    {
        std::string cfgText;
        if (readFileStrict(fs::path(dir) / "settings.cfg", cfgText) &&
            cfgText.find("outsider_past") == std::string::npos) // older run: write the new keys with their defaults
            writeFile(fs::path(dir) / "settings.cfg", settingsText(s));
    }
    const fs::path d(dir);
    std::error_code ec;
    if (!fs::exists(d / "state.txt", ec)) { err = "no state.txt in " + dir; return false; }
    const auto stMap = readState(d);
    auto getInt = [&](const char* k, int& dst) -> bool {
        auto it = stMap.find(k);
        if (it == stMap.end() || it->second.empty()) return false;
        char* end = nullptr;
        const long v = std::strtol(it->second.c_str(), &end, 10);
        if (end == it->second.c_str()) return false;
        dst = (int)v;
        return true;
    };
    std::string origin = stMap.count("champion_tier") && !stMap.at("champion_tier").empty() ? stMap.at("champion_tier") : "clone";
    std::string savedSettings = stMap.count("settings") ? stMap.at("settings") : "";
    int cid = 0, parent = -1, born = 0, pid = -1;
    nextGen = nextId = -1;
    getInt("next_generation", nextGen);
    getInt("next_id", nextId);
    getInt("champion_id", cid);
    getInt("champion_parent", parent);
    getInt("champion_born", born);
    getInt("pruned_id", pid);
    if (nextGen < 0 || nextId < 0) { err = "state.txt is incomplete"; return false; }

    // A run records the settings it used. If settings.cfg no longer matches (edited between
    // sessions, or a run from before this was tracked), the change is logged.
    if (savedSettings != settingsFingerprint(s))
        appendSettingsHistory(d, nextGen,
                              savedSettings.empty() ? "settings in use (first recorded on resume)"
                                                    : "settings.cfg was changed between sessions",
                              s);

    // Rows written by a generation that never reached state.txt are dropped, so the
    // generation runs again and writes them once.
    trimTail(d / "log.csv", nextGen);
    trimTail(d / "checks.csv", nextGen);
    trimTail(d / "history.csv", nextGen);
    trimTail(d / "lineage.csv", nextId);

    // champion.gb is written just before state.txt; if they disagree (or champion.gb was truncated
    // by a crash), the champion state.txt names is taken from champions/.
    std::string text;
    const bool haveChampFile = readFileStrict(d / "champion.gb", text);
    const int fileId = haveChampFile ? headerId(text) : -1;
    bool loaded = false;
    if (haveChampFile && !text.empty() && (fileId < 0 || fileId == cid)) {
        if (makeGenome(text, champion, err) && (!champion.ast.empty() || !championFromFiles(d, cid, champion)))
            loaded = true;
    }
    if (!loaded && !championFromFiles(d, cid, champion)) {
        if (!haveChampFile) { err = "no champion.gb in " + dir; return false; }
        if (text.empty()) {
            if (!makeGenome(text, champion, err)) { err = "champion.gb " + err; return false; }
        } else {
            err = "champion.gb is champion #" + std::to_string(fileId) + " but state.txt names #" + std::to_string(cid) +
                  ", which is not in champions/";
            return false;
        }
    }
    champion.id = cid;
    champion.parent = parent;
    champion.born = born;
    champion.origin = tierFromName(origin);
    champion.edits = parent < 0 ? "ancestor" : "(see champions/)";
    const auto rows = readLineage(d / "lineage.csv", {cid});
    if (rows.count(cid)) applyLineage(champion, rows.at(cid));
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
        std::ofstream f(d / "log.csv", std::ios::app | std::ios::binary);
        f << r.gen << "," << champ.id << "," << (r.changed ? 1 : 0) << "," << r.winner;
        for (int i = 0; i < 4; ++i) {
            std::snprintf(buf, sizeof buf, "%.4f", r.slots[i].points / rounds);
            f << "," << ev.label(i) << "," << buf << "," << r.slots[i].wins << "," << r.slots[i].kills;
        }
        std::snprintf(buf, sizeof buf, "%.1f", r.avgTicks);
        f << "," << buf << "," << countStatements(champ.ast) << ",";
        if (r.hasBench) { std::snprintf(buf, sizeof buf, "%.4f", r.bench); f << buf; }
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
        std::ofstream f(d / "lineage.csv", std::ios::app | std::ios::binary);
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
    std::error_code ec;
    // checks.csv: held-out score and the history check, one line per generation that ran either
    if (r.hasHoldout || !r.history.empty()) {
        const fs::path cp = d / "checks.csv";
        if (!fs::exists(cp, ec) || fs::file_size(cp, ec) == 0)
            writeFile(cp, "generation,champion_id,holdout_ppr,history_tested,history_mean_lead,history_worst_lead,"
                          "history_worst_id,history_worst_gen,history_losses\n");
        std::ofstream f(cp, std::ios::app | std::ios::binary);
        f << r.gen << "," << champ.id << ",";
        if (r.hasHoldout) { std::snprintf(buf, sizeof buf, "%.4f", r.holdout); f << buf; }
        f << "," << r.history.size() << ",";
        if (!r.history.empty()) {
            double sum = 0;
            int losses = 0;
            const HistoryEntry* worst = &r.history[0];
            for (auto& h : r.history) {
                sum += h.lead;
                if (h.lead < -2 * h.se) ++losses; // clearly worse than that old champion
                if (h.lead < worst->lead) worst = &h;
            }
            std::snprintf(buf, sizeof buf, "%.4f,%.4f", sum / r.history.size(), worst->lead);
            f << buf << "," << worst->id << "," << worst->gen << "," << losses;
        } else {
            f << ",,,,";
        }
        f << "\n";
    }
    if (!r.history.empty()) {
        const fs::path hp = d / "history.csv";
        if (!fs::exists(hp, ec) || fs::file_size(hp, ec) == 0)
            writeFile(hp, "generation,champion_id,old_id,old_generation,lead,se\n");
        std::ofstream f(hp, std::ios::app | std::ios::binary);
        for (auto& h : r.history) {
            std::snprintf(buf, sizeof buf, "%.4f,%.4f", h.lead, h.se);
            f << r.gen << "," << champ.id << "," << h.id << "," << h.gen << "," << buf << "\n";
        }
    }
    if (r.archived) writeArchiveFiles(d, ev.archive());
    if (r.newBest) {
        std::snprintf(buf, sizeof buf, "best held-out score %.4f in generation %d", ev.bestHoldout(), ev.bestGen());
        writeFile(d / "best.gb", championFile(ev.best(), std::string(buf) + " (vs " + ev.settings().holdout + ")"));
    }
    if (ev.settings().replayEvery > 0 && r.gen % ev.settings().replayEvery == 0) {
        fs::create_directories(d / "replays", ec);
        writeFile(d / "replays" / ("gen_" + pad6(r.gen) + ".json"), ev.replayJson(0));
    }

    // state last, so a crash mid-write leaves the previous consistent state; resuming
    // trims anything this generation already appended (see runLoad)
    std::string st = "next_generation " + std::to_string(ev.nextGeneration()) + "\nnext_id " +
                     std::to_string(ev.nextId()) + "\nchampion_id " + std::to_string(champ.id) +
                     "\nchampion_parent " + std::to_string(champ.parent) + "\nchampion_born " +
                     std::to_string(champ.born) + "\nchampion_tier " +
                     (champ.parent < 0 ? "ancestor" : tierName(champ.origin)) + "\npruned_id " +
                     std::to_string(ev.prunedId()) + "\n";
    if (ev.hasBest()) {
        char hb[64];
        std::snprintf(hb, sizeof hb, "%.17g", ev.bestHoldout());
        st += "best_id " + std::to_string(ev.best().id) + "\nbest_gen " + std::to_string(ev.bestGen()) +
              "\nbest_holdout " + hb + "\n";
    }
    st += "archive " + archiveStateValue(ev.archive()) + "\n";
    st += "settings " + settingsFingerprint(ev.settings()) + "\n";
    if (writeFile(d / "state.txt", st) && r.archived) removeStaleArchiveFiles(d, ev.archive());
}

void runLoadArchive(const std::string& dir, Evolver& ev) {
    const fs::path d(dir);
    std::error_code ec;
    struct Snap { int gen, id; fs::path path; };
    auto list = [&](const fs::path& folder) {
        std::vector<Snap> v;
        for (auto& e : fs::directory_iterator(folder, ec)) {
            int g, id;
            if (parseSnapshotName(e.path(), g, id)) v.push_back({g, id, e.path()});
        }
        std::sort(v.begin(), v.end(), [](const Snap& a, const Snap& b) { return a.gen != b.gen ? a.gen < b.gen : a.id < b.id; });
        return v;
    };
    auto load = [](const Snap& s, ArchiveEntry& out) {
        std::string text;
        if (!readFileStrict(s.path, text)) return false;
        std::string err;
        if (!makeGenome(text, out.g, err)) return false;
        out.g.id = s.id;
        out.gen = s.gen;
        return true;
    };

    std::vector<ArchiveEntry> a;
    const auto state = readState(d);
    const auto member = state.find("archive");
    const bool haveArchive = fs::is_directory(d / "archive", ec);
    if (member != state.end()) {
        // The members state.txt lists (files beyond them belong to an unfinished generation).
        std::stringstream ss(member->second);
        for (std::string item; std::getline(ss, item, ',');) {
            const size_t colon = item.find(':');
            if (colon == std::string::npos) continue;
            char* e1 = nullptr;
            char* e2 = nullptr;
            const long g = std::strtol(item.c_str(), &e1, 10);
            const long id = std::strtol(item.c_str() + colon + 1, &e2, 10);
            if (e1 == item.c_str() || e2 == item.c_str() + colon + 1) continue;
            ArchiveEntry e;
            const Snap snap{(int)g, (int)id, d / "archive" / ("gen_" + pad6((int)g) + "_id_" + std::to_string((int)id) + ".gb")};
            if (load(snap, e) || championFromFiles(d, (int)id, e.g)) {
                e.g.id = (int)id;
                e.gen = (int)g;
                a.push_back(std::move(e));
            }
        }
    } else if (haveArchive) {
        for (const Snap& s : list(d / "archive")) {
            ArchiveEntry e;
            if (s.gen < ev.nextGeneration() && load(s, e)) a.push_back(std::move(e));
        }
    } else {
        // Older run: the champion at generation 0, every, 2*every, ... from champions/.
        const int every = ev.settings().archiveEvery;
        const std::vector<Snap> snaps = list(d / "champions");
        if (every > 0 && !snaps.empty()) {
            size_t i = 0;
            int lastId = -1;
            for (int target = 0; target < ev.nextGeneration(); target += every) {
                while (i + 1 < snaps.size() && snaps[i + 1].gen <= target) ++i;
                if (snaps[i].gen > target || snaps[i].id == lastId) continue;
                ArchiveEntry e;
                if (load(snaps[i], e)) {
                    e.gen = target;
                    lastId = snaps[i].id;
                    a.push_back(std::move(e));
                }
            }
        }
    }
    // Parent, tier and edits for the headers.
    std::set<int> ids;
    for (auto& e : a) ids.insert(e.g.id);
    const auto rows = readLineage(d / "lineage.csv", ids);
    for (auto& e : a)
        if (rows.count(e.g.id)) applyLineage(e.g, rows.at(e.g.id));
    ev.setArchive(std::move(a));
    if (!ev.archive().empty() || haveArchive) {
        writeArchiveFiles(d, ev.archive());
        removeStaleArchiveFiles(d, ev.archive());
    }
}

void runLoadBest(const std::string& dir, Evolver& ev) {
    const fs::path d(dir);
    const auto state = readState(d);
    int id = -1, gen = -1;
    double score = 0;
    bool haveBest = false;
    if (state.count("best_id") && state.count("best_holdout") && !state.at("best_holdout").empty()) {
        id = std::atoi(state.at("best_id").c_str());
        gen = state.count("best_gen") ? std::atoi(state.at("best_gen").c_str()) : -1;
        score = std::strtod(state.at("best_holdout").c_str(), nullptr);
        haveBest = id >= 0;
    } else {
        // Older run: the highest held-out score in checks.csv (first one on ties).
        std::ifstream f(d / "checks.csv");
        std::string line;
        std::getline(f, line);
        while (std::getline(f, line)) {
            const size_t c1 = line.find(',');
            if (c1 == std::string::npos) continue;
            const size_t c2 = line.find(',', c1 + 1);
            if (c2 == std::string::npos) continue;
            const size_t c3 = line.find(',', c2 + 1);
            const std::string hs = c3 == std::string::npos ? line.substr(c2 + 1) : line.substr(c2 + 1, c3 - c2 - 1);
            if (hs.empty()) continue;
            char* end = nullptr;
            const double h = std::strtod(hs.c_str(), &end);
            if (end == hs.c_str()) continue;
            const int g = std::atoi(line.c_str());
            const int cid = std::atoi(line.c_str() + c1 + 1);
            if (!haveBest || h > score) { score = h; id = cid; gen = g; haveBest = true; }
        }
    }
    if (!haveBest || id < 0) return;
    Genome g;
    if (!championFromFiles(d, id, g)) return;
    const auto rows = readLineage(d / "lineage.csv", {id});
    if (rows.count(id)) applyLineage(g, rows.at(id));
    ev.setBest(g, score, gen);
    char buf[96];
    std::snprintf(buf, sizeof buf, "best held-out score %.4f in generation %d", score, gen);
    const std::string text = championFile(g, std::string(buf) + " (vs " + ev.settings().holdout + ")");
    if (readAll(d / "best.gb") != text) writeFile(d / "best.gb", text);
}

void runChangeSettings(const std::string& dir, int gen, const EvolveSettings& s) {
    writeFile(fs::path(dir) / "settings.cfg", settingsText(s));
    appendSettingsHistory(fs::path(dir), gen, "changed in the GUI", s);
}

} // namespace gb
