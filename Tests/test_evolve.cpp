// Phase 2 tests: parser/printer round trips, mutation validity, scoring,
// and evolution determinism (threads, resume). Exit code 0 means all passed.
#include "evolve.hpp"

#include <cstdio>
#include <set>
#include <sstream>

using namespace gb;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

static bool sameCode(const Program& a, const Program& b) {
    if (a.code.size() != b.code.size()) return false;
    for (size_t i = 0; i < a.code.size(); ++i)
        if (a.code[i].op != b.code[i].op || a.code[i].a != b.code[i].a || a.code[i].b != b.code[i].b) return false;
    return true;
}

static const char* kScripts[] = {
    "move",
    "scan ahead 1\nif seen == ENEMY then attack",
    "a = 1 + 2 * 3 - -4 % 2\nb = not a == 1 or a < 2 and b >= 3\nc = (a + b) * (a - b)\nd = a - (b - c)\n",
    "if a then move\nif a\n wait\nelif b\n turn left\nelse\n attack ahead 2\nend\n",
    "while energy > 10\n scan at x + 3, y - 2\n if seen == BATTERY then break\n mem[i % 4] = mem[i] + dist(1, 2)\nend\n",
    "x1 = max(min(1,2),abs(-3))\nif not (a and b) then defend\nif (not a) == 1 then refuel\nq = -(-5)\n",
    "if attacked then\n  turn hit_dir\n  attack\nend\nscan ahead 1\nif seen == ENEMY then\n  attack\nelif seen == WALL then\n"
    "  turn right\nelse\n  if rand(12) == 0 then turn right\n  move\nend\n",
};

static int changedLines(const std::string& a, const std::string& b) {
    std::multiset<std::string> la, lb;
    std::istringstream sa(a), sb(b);
    std::string l;
    while (std::getline(sa, l)) la.insert(l);
    while (std::getline(sb, l)) lb.insert(l);
    int d = 0;
    for (auto& x : lb) {
        auto it = la.find(x);
        if (it != la.end()) la.erase(it); else ++d;
    }
    return d + (int)la.size();
}

int main() {
    // ---- printer round trip keeps the exact bytecode ----
    for (auto src : kScripts) {
        Block ast, ast2;
        Program p1, p2;
        CompileError e;
        CHECK(parse(src, ast, e));
        CHECK(compile(src, p1, e));
        const std::string printed = printScript(ast);
        CHECK(compile(printed, p2, e));
        CHECK(sameCode(p1, p2));
        CHECK(parse(printed, ast2, e));
        CHECK(printScript(ast2) == printed);
    }
    {   // break outside a loop is caught at code generation too
        Block b{Stmt()};
        b[0].k = SK::Break;
        Program p;
        CompileError e;
        CHECK(!compileAst(b, p, e));
    }

    // ---- mutation: always valid, within limits, and the tiers scale ----
    {
        MutateLimits lim;
        Rng rng(99);
        double size[4] = {0, 0, 0, 0};
        int made[4] = {0, 0, 0, 0}, bad = 0;
        for (auto src : kScripts) {
            Block cur;
            CompileError e;
            parse(src, cur, e);
            for (int step = 0; step < 600; ++step) {
                Tier t = (Tier)(1 + rng.below(3));
                Block m;
                std::string sum;
                if (!mutate(cur, t, rng, lim, m, sum)) continue;
                ++made[(int)t];
                const std::string txt = printScript(m);
                Program a, b;
                Block re;
                bool ok = compile(txt, a, e) && compileAst(m, b, e) && sameCode(a, b) && parse(txt, re, e) &&
                          printScript(re) == txt && countStatements(m) <= lim.maxStatements &&
                          blockDepth(m) <= lim.maxDepth && txt != printScript(cur) && !sum.empty();
                if (!ok) ++bad;
                size[(int)t] += changedLines(printScript(cur), txt);
                if (rng.chance(0.3)) cur = m;
            }
        }
        CHECK(bad == 0);
        CHECK(made[1] > 500 && made[2] > 500 && made[3] > 500);
        double micro = size[1] / made[1], local = size[2] / made[2], macro = size[3] / made[3];
        std::printf("avg changed lines: micro %.1f, local %.1f, macro %.1f\n", micro, local, macro);
        CHECK(micro <= 2.0 + 1e-9);
        CHECK(micro < local && local < macro);
    }
    {   // mutation is reproducible from its seed
        Block parent, a, b;
        CompileError e;
        parse(kScripts[6], parent, e);
        std::string sa, sb;
        Rng r1(5), r2(5);
        CHECK(mutate(parent, Tier::Macro, r1, MutateLimits(), a, sa));
        CHECK(mutate(parent, Tier::Macro, r2, MutateLimits(), b, sb));
        CHECK(printScript(a) == printScript(b) && sa == sb);
    }

    // ---- scoring ----
    {
        Program killer, victim;
        CompileError e;
        compile("attack", killer, e);
        compile("wait", victim, e);
        Rules r;
        r.attackDamage = 600;
        Layout L;
        L.robots = {{5, 5, 1}, {6, 5, 3}};
        Arena a(r, {&killer, &victim}, 1, &L);
        a.tick();
        auto s = scoreBattle(a, ScoreWeights());
        // winner: 1st place 5 + kill 2 + 600 damage * 0.01 + 1 tick * 0.001
        CHECK(std::abs(s[0] - 13.001) < 1e-9);
        CHECK(std::abs(s[1] - 3.001) < 1e-9);
    }
    {   // shared placement is split, strikes are capped
        Program idle, loop;
        CompileError e;
        compile("wait", idle, e);
        compile("while 1\n a = a + 1\nend", loop, e);
        Layout L;
        L.robots = {{5, 5, 1}, {20, 20, 1}};
        Arena a(Rules(), {&idle, &loop}, 1, &L);
        while (!a.over()) a.tick();
        auto s = scoreBattle(a, ScoreWeights());
        CHECK(a.tickCount() == 500);
        CHECK(std::abs(s[0] - (4.0 + 0.5)) < 1e-9);              // (5 + 3) / 2 + 500 ticks
        CHECK(std::abs(s[1] - (4.0 + 0.5 - 0.05 * 50)) < 1e-9);  // 500 strikes capped at 50
        ScoreWeights w;
        w.place[0] = 10;
        w.place[1] = 0;
        CHECK(std::abs(scoreBattle(a, w)[0] - (5.0 + 0.5)) < 1e-9);
    }
    {   // settings round trip
        EvolveSettings s, t;
        std::string err;
        CHECK(applySetting(s, "w_place", "6, 2, 1, -1", err));
        CHECK(applySetting(s, "w_kill", "3.5", err));
        CHECK(applySetting(s, "confidence", "1.5", err));
        CHECK(!applySetting(s, "w_nonsense", "1", err));
        CHECK(!applySetting(s, "rounds", "lots", err));
        std::istringstream in(settingsText(s));
        std::string line;
        while (std::getline(in, line)) {
            size_t eq = line.find('=');
            if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
            CHECK(applySetting(t, line.substr(0, eq), line.substr(eq + 1), err));
        }
        CHECK(settingsText(s) == settingsText(t));
        CHECK(t.weights.place[3] == -1 && t.weights.kill == 3.5 && t.confidence == 1.5);
    }

    // ---- evolution is deterministic across thread counts and resume ----
    {
        EvolveSettings s;
        s.seed = 77;
        s.rounds = 24;
        s.benchEvery = 0;
        s.confidence = 0; // accept any lead so the champion actually moves in a short test
        s.confirmConfidence = 0;
        s.confirmRounds = 12;
        s.outsiderRounds = 6;
        s.pruneEvery = 3; // prune passes at generations 3 and 6, on both sides of the resume
        s.pruneRounds = 10;
        auto runFor = [&](int threads, int gens) {
            EvolveSettings t = s;
            t.threads = threads;
            Evolver ev(t);
            std::string err;
            ev.start({kScripts[6]}, err);
            std::vector<double> pts;
            for (int g = 0; g < gens; ++g) pts.push_back(ev.step().slots[0].points);
            return std::make_pair(ev.champion().source, pts);
        };
        auto a = runFor(1, 8), b = runFor(3, 8);
        CHECK(a.first == b.first);
        CHECK(a.second == b.second);

        Evolver first(s);
        std::string err;
        first.start({kScripts[6]}, err);
        for (int g = 0; g < 4; ++g) first.step();
        Genome saved;
        CHECK(makeGenome(first.champion().source, saved, err)); // what runLoad reads back
        saved.id = first.champion().id;
        saved.parent = first.champion().parent;
        Evolver second(s);
        saved.origin = first.champion().origin;
        second.resume(first.nextGeneration(), first.nextId(), saved, first.prunedId());
        for (int g = 0; g < 4; ++g) second.step();
        CHECK(second.champion().source == a.first);
        CHECK(second.nextGeneration() == 8);

        // a different seed gives a different history
        s.seed = 78;
        Evolver other(s);
        other.start({kScripts[6]}, err);
        for (int g = 0; g < 8; ++g) other.step();
        CHECK(other.champion().source != a.first || other.nextId() != 0);
    }
    {   // up to 4 starting scripts fight in generation 0
        EvolveSettings s;
        s.rounds = 10;
        s.benchEvery = 0;
        Evolver ev(s);
        std::string err;
        CHECK(ev.start({kScripts[0], kScripts[1], kScripts[6]}, err));
        ev.step();
        CHECK(ev.contestants()[1].edits == "ancestor" && ev.contestants()[2].edits == "ancestor");
        CHECK(ev.contestants()[3].origin != Tier::Clone);
        ev.step();
        CHECK(ev.contestants()[1].edits != "ancestor");
        CHECK(!ev.start({"move", "frobnicate"}, err));
    }

    {   // roundSetup rebuilds a scored battle exactly (used by the GUI's Watch and showcase)
        EvolveSettings s;
        s.seed = 4242;
        s.rounds = 1;
        s.benchEvery = 0;
        Evolver ev(s);
        std::string err;
        ev.start({kScripts[6]}, err);
        GenerationResult r = ev.step();
        int order[4];
        uint64_t seed = roundSetup(s, r.gen, 0, order);
        std::vector<const Program*> p(4);
        for (int i = 0; i < 4; ++i) p[i] = &ev.contestants()[order[i]].prog;
        Arena a(s.rules, p, seed);
        while (!a.over()) a.tick();
        auto pts = scoreBattle(a, s.weights);
        for (int i = 0; i < 4; ++i) CHECK(std::abs(pts[i] - r.slots[order[i]].points) < 1e-9);
    }

    {   // prune removes dead code only, and the pruned script scores identically
        const char* bloated =
            "if seen > ENEMY then\n  turn left\n  move\nend\n"   // seen is never above ENEMY
            "unused = x + 3\n"                                     // never read
            "if attacked then\n  if attacked then\n    turn hit_dir\n    attack\n  end\nend\n"
            "scan ahead 1\nif seen == ENEMY then\n  attack\nelif seen == WALL then\n  turn right\n"
            "else\n  if rand(8) == 0 then turn left\n  move\nend\n"
            "if dir < NORTH then\n  defend\nend\n";                // dir is never below NORTH
        EvolveSettings s;
        s.seed = 99;
        s.rounds = 20;
        s.benchEvery = 0;
        s.pruneEvery = 1;
        s.pruneRounds = 30;
        s.confidence = 1e9; // nobody takes over, so generation 1 prunes the ancestor itself
        Evolver ev(s);
        std::string err;
        CHECK(ev.start({bloated}, err));
        Genome before = ev.champion();
        ev.step();                         // generation 0: never pruned
        CHECK(ev.champion().id == before.id);
        GenerationResult r = ev.step();    // generation 1: prune pass
        CHECK(r.pruneRan);
        CHECK(r.pruned >= 5);
        const Genome& after = ev.champion();
        CHECK(after.origin == Tier::Prune && after.parent == before.id);
        CHECK(after.source.find("seen > ENEMY") == std::string::npos);
        CHECK(after.source.find("unused") == std::string::npos);
        CHECK(after.source.find("dir < NORTH") == std::string::npos);
        CHECK(after.source.find("attack") != std::string::npos);
        // same behaviour: equal scores on battles the prune pass never saw
        for (uint64_t seed = 5000; seed < 5010; ++seed) {
            Program wander;
            CompileError ce;
            compile(builtinBot("wanderer"), wander, ce);
            auto play = [&](const Program& p) {
                Arena a(s.rules, {&p, &wander, &p, &wander}, seed);
                while (!a.over()) a.tick();
                return scoreBattle(a, s.weights);
            };
            CHECK(play(before.prog) == play(after.prog));
        }
        GenerationResult r2 = ev.step(); // generation 2: champion already pruned, no second pass
        CHECK(!r2.pruneRan);
        for (const Simplification& sm : simplifications(before.ast)) {
            Program p;
            CompileError ce;
            CHECK(compileAst(sm.ast, p, ce));
        }
    }
    {   // confirmation and outsider bookkeeping
        EvolveSettings s;
        s.seed = 314;
        s.rounds = 30;
        s.benchEvery = 0;
        s.confidence = 0;
        s.outsiderRounds = 10;
        s.confirmRounds = 30;
        s.pruneEvery = 0;
        Evolver ev(s);
        std::string err;
        CHECK(ev.outsiderError().empty());
        ev.start({kScripts[6]}, err);
        int takeovers = 0, rejected = 0;
        for (int g = 0; g < 12; ++g) {
            GenerationResult r = ev.step();
            CHECK(r.outsiderRounds == 10);
            if (r.changed) {
                ++takeovers;
                CHECK(r.confirmed && r.confirmSlot == r.winner);
            }
            rejected += r.failedConfirm;
            if (r.confirmSlot >= 0 && !r.changed) CHECK(!r.confirmed && r.failedConfirm > 0);
        }
        CHECK(takeovers + rejected > 0);
        s.outsider = "no_such_bot";
        Evolver bad(s);
        CHECK(!bad.outsiderError().empty());
        bad.start({kScripts[6]}, err);
        CHECK(bad.step().outsiderRounds == 0);
        s.outsider = "hunter, camper";
        Evolver two(s);
        CHECK(two.outsiderError().empty());
    }

    if (failures == 0) std::puts("all evolution tests passed");
    else std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
