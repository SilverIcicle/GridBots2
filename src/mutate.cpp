#include "mutate.hpp"

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <set>

namespace gb {

const char* tierName(Tier t) {
    switch (t) {
        case Tier::Clone: return "clone";
        case Tier::Micro: return "micro";
        case Tier::Local: return "local";
        case Tier::Macro: return "macro";
        case Tier::Prune: return "prune";
    }
    return "?";
}

namespace {

// ---------------------------------------------------------------- tree walking
struct StmtRef {
    Block* block;
    int index;
    Stmt& get() const { return (*block)[index]; }
};

void collectStmts(Block& b, std::vector<StmtRef>& out) {
    for (int i = 0; i < (int)b.size(); ++i) {
        out.push_back({&b, i});
        for (auto& inner : b[i].blocks) collectStmts(inner, out);
    }
}

void collectBlocks(Block& b, std::vector<Block*>& out) {
    out.push_back(&b);
    for (auto& s : b)
        for (auto& inner : s.blocks) collectBlocks(inner, out);
}

void walkExpr(Expr& e, std::vector<Expr*>& out) {
    out.push_back(&e);
    for (auto& k : e.kids) walkExpr(k, out);
}

void collectExprs(Block& b, std::vector<Expr*>& out) {
    for (auto& s : b) {
        // "build wall" keeps its type: "build enemy" would only ever fail
        if (!(s.k == SK::Act && s.act == ActKind::Build))
            for (auto& a : s.args) walkExpr(a, out);
        for (auto& inner : s.blocks) collectExprs(inner, out);
    }
}

void collectVars(const Expr& e, std::set<std::string>& out) {
    if (e.k == EK::Var) out.insert(e.name);
    for (auto& k : e.kids) collectVars(k, out);
}

void collectVars(const Block& b, std::set<std::string>& out) {
    for (auto& s : b) {
        if (s.k == SK::Assign) out.insert(s.var);
        for (auto& a : s.args) collectVars(a, out);
        for (auto& inner : s.blocks) collectVars(inner, out);
    }
}

bool hasAction(const Block& b) {
    for (auto& s : b) {
        if (s.k == SK::Act) return true;
        for (auto& inner : s.blocks) if (hasAction(inner)) return true;
    }
    return false;
}

int countStmt(const Stmt& s) {
    int n = 1;
    for (auto& inner : s.blocks) n += countStatements(inner);
    return n;
}

// First line of a statement as it would print, for mutation summaries.
std::string brief(const Stmt& s) {
    std::string t = printScript(Block{s});
    size_t nl = t.find('\n');
    if (nl != std::string::npos) t = t.substr(0, nl);
    size_t first = t.find_first_not_of(' ');
    t = first == std::string::npos ? "" : t.substr(first);
    if (t.size() > 40) t = t.substr(0, 37) + "...";
    return "'" + t + "'";
}

std::string exprText(const Expr& e) {
    Stmt s;
    s.k = SK::Assign;
    s.var = "_";
    s.args.push_back(e);
    std::string t = printScript(Block{s});
    return t.substr(4, t.size() - 5); // strip "_ = " and newline
}

bool isCompare(Op op) { return op == Op::Eq || op == Op::Ne || op == Op::Lt || op == Op::Le || op == Op::Gt || op == Op::Ge; }

// ---------------------------------------------------------------- random generators
struct Gen {
    Rng& r;
    std::vector<std::string> vars;

    explicit Gen(Rng& rng) : r(rng) {}

    void refresh(const Block& b) {
        std::set<std::string> s;
        collectVars(b, s);
        vars.assign(s.begin(), s.end());
    }

    int pick(std::initializer_list<double> w) {
        double total = 0;
        for (double x : w) total += x;
        double u = r.unit() * total;
        int i = 0;
        for (double x : w) {
            if (u < x) return i;
            u -= x;
            ++i;
        }
        return (int)w.size() - 1;
    }

    int pickv(const std::vector<double>& w) { // same draw as pick(), for a list built at run time
        double total = 0;
        for (double x : w) total += x;
        double u = r.unit() * total;
        for (size_t i = 0; i < w.size(); ++i) {
            if (u < w[i]) return (int)i;
            u -= w[i];
        }
        return (int)w.size() - 1;
    }
    bool has(const char* t) const {
        for (auto& s : types) if (s == t) return true;
        return false;
    }
    // Scan results conditions can compare seen with. Newer types join only when
    // in build_types, so runs without them draw exactly as before.
    std::vector<const char*> cellNames() const {
        std::vector<const char*> c = {"enemy", "battery", "wall", "empty", "turret", "mine"};
        if (has("charger")) c.push_back("charger");
        if (has("smoke")) c.push_back("smoke");
        if (has("snare")) c.push_back("snare");
        if (has("bomb")) c.push_back("bomb");
        if (has("harvester")) c.push_back("harvester");
        return c;
    }
    Expr cell() {
        static const char* c[] = {"enemy", "battery", "wall", "empty", "turret", "mine"};
        if (build) { // seen == MINE: a mine clicked
            std::vector<double> w = {3, 2, 2, 1, 1, 1};
            const auto names = cellNames();
            w.resize(names.size(), 1);
            return makeConst(names[pickv(w)]);
        }
        return makeConst(c[pick({3, 2, 2, 1})]);
    }
    // A build type from build_types. With only the first three types this is the original
    // uniform draw; with any newer type, mine and turret are twice as likely as the rest.
    Expr buildType() {
        bool newer = false;
        for (auto& t : types) newer = newer || !(t == "wall" || t == "mine" || t == "turret");
        if (!newer) return makeConst(types[r.below((int)types.size())].c_str());
        std::vector<double> w;
        for (auto& t : types) w.push_back(t == "mine" || t == "turret" ? 2 : 1);
        return makeConst(types[pickv(w)].c_str());
    }
    Expr direction() {
        static const char* d[] = {"north", "east", "south", "west"};
        return makeConst(d[r.below(4)]);
    }
    Expr offset(int senseId, int d) {
        if (d == 0) return makeSense(senseId);
        return makeBin(d > 0 ? Op::Add : Op::Sub, makeSense(senseId), makeNum(d > 0 ? d : -d));
    }

    Expr cond() {
        // With tripwires available, conditions can also ask whether one was crossed (tripx > -1);
        // with decoys, whether this robot is a clone. Without them the draw is the original one.
        std::vector<double> w = {4, 1, 2, 1, 2, 1, 1, 2, 1, 1, 0.5, 0.5, 0.5, vars.empty() ? 0.0 : 1.0};
        const int tripK = build && has("tripwire") ? (w.push_back(1), (int)w.size() - 1) : -1;
        const int cloneK = build && has("decoy") ? (w.push_back(1), (int)w.size() - 1) : -1;
        const int shieldK = build && has("shield") ? (w.push_back(1), (int)w.size() - 1) : -1;
        const int k = pickv(w);
        if (k == tripK) return makeBin(Op::Ge, makeSense(S_TRIPX), makeNum(0));
        if (k == cloneK) return r.below(2) ? makeSense(S_CLONE) : makeNot(makeSense(S_CLONE));
        if (k == shieldK) return r.below(2) ? makeSense(S_ISSHIELDED) : makeNot(makeSense(S_ISSHIELDED));
        switch (k) {
            case 0: return makeBin(Op::Eq, makeSense(S_SEEN), cell());
            case 1: return makeBin(Op::Ne, makeSense(S_SEEN), cell());
            case 2: return makeBin(Op::Lt, makeSense(S_ENERGY), makeNum(50 * r.range(2, 9)));
            case 3: return makeBin(Op::Gt, makeSense(S_ENERGY), makeNum(50 * r.range(2, 9)));
            case 4: return makeSense(S_ATTACKED);
            case 5: return makeNot(makeSense(S_ACT_OK));
            case 6: return makeSense(S_ACT_OK);
            case 7: return makeBin(Op::Eq, makeCall(Op::Rand, makeNum(r.range(2, 12))), makeNum(0));
            case 8: return makeBin(Op::Eq, makeSense(S_DIR), direction());
            case 9: return makeBin(r.chance(0.5) ? Op::Lt : Op::Gt, makeSense(r.chance(0.5) ? S_X : S_Y),
                                   makeNum(r.range(2, 37)));
            case 10: return makeBin(Op::Lt, makeSense(S_ALIVE), makeNum(r.range(3, 4)));
            case 11: return makeBin(Op::Eq, makeBin(Op::Mod, makeSense(S_TICK), makeNum(r.range(2, 20))), makeNum(0));
            case 12: return makeBin(Op::Eq, makeSense(S_SEEN_DIR), direction());
            default: {
                if (vars.empty()) return makeSense(S_ATTACKED);
                static const Op ops[] = {Op::Eq, Op::Gt, Op::Lt};
                return makeBin(ops[r.below(3)], makeVar(vars[r.below((int)vars.size())]), makeNum(r.range(0, 10)));
            }
        }
    }

    bool build = false; // offer "build"; off keeps the draws of runs from before building existed
    std::vector<std::string> types = {"wall", "mine", "turret"}; // build_types

    Stmt action() {
        const int k = build ? pick({4, 2, 2, 1, 1, 1, 3, 3, 1, 1.5, 1, 0.3, 2})
                            : pick({4, 2, 2, 1, 1, 1, 3, 3, 1, 1.5, 1, 0.3});
        switch (k) {
            case 0: return makeAct(ActKind::Move);
            case 1: { Stmt s = makeAct(ActKind::Turn); s.turnMode = 1; return s; }
            case 2: { Stmt s = makeAct(ActKind::Turn); s.turnMode = 2; return s; }
            case 3: { Stmt s = makeAct(ActKind::Turn); s.turnMode = 3; return s; }
            case 4: return makeAct(ActKind::Turn, makeCall(Op::Rand, makeNum(4)));
            case 5: return makeAct(ActKind::Turn, makeSense(S_HIT_DIR));
            case 6: {
                int n = r.chance(0.5) ? 1 : r.chance(0.5) ? r.range(2, 3) : r.range(4, 10);
                return makeAct(ActKind::ScanAhead, makeNum(n));
            }
            case 7: return makeAct(ActKind::Attack, makeNum(1));
            case 8: return makeAct(ActKind::Defend);
            case 9: return makeAct(ActKind::Refuel);
            case 10: return scanAt();
            case 12: return makeAct(ActKind::Build, buildType());
            default: return makeAct(ActKind::Idle);
        }
    }

    Stmt scanAt() {
        int dx = 0, dy = 0;
        while (dx == 0 && dy == 0) { dx = r.range(-6, 6); dy = r.range(-6, 6); }
        Stmt s = makeAct(ActKind::ScanAt);
        s.args.push_back(offset(S_X, dx));
        s.args.push_back(offset(S_Y, dy));
        return s;
    }

    Stmt assign() {
        Stmt s;
        s.k = SK::Assign;
        if (!vars.empty() && (vars.size() >= 6 || r.chance(0.6))) s.var = vars[r.below((int)vars.size())];
        else {
            for (int i = 1;; ++i) {
                std::string n = "v" + std::to_string(i);
                if (std::find(vars.begin(), vars.end(), n) == vars.end()) { s.var = n; break; }
            }
        }
        switch (pick({1, 1, 1, 1, 1, 2, 1, 1})) {
            case 0: s.args.push_back(makeSense(S_X)); break;
            case 1: s.args.push_back(makeSense(S_Y)); break;
            case 2: s.args.push_back(makeSense(S_ENERGY)); break;
            case 3: s.args.push_back(makeSense(S_TICK)); break;
            case 4: s.args.push_back(makeSense(S_SEEN)); break;
            case 5: s.args.push_back(makeBin(Op::Add, makeVar(s.var), makeNum(1))); break;
            case 6: s.args.push_back(makeCall(Op::Rand, makeNum(10))); break;
            default: s.args.push_back(makeSense(S_DIR)); break;
        }
        return s;
    }

    Stmt ifBlock() {
        Stmt s;
        s.k = SK::If;
        s.args.push_back(cond());
        Block body;
        int n = r.range(1, 3);
        for (int i = 0; i < n; ++i) body.push_back(action());
        s.blocks.push_back(std::move(body));
        if (r.chance(0.3)) {
            s.args.push_back(cond());
            s.blocks.push_back(Block{action()});
        }
        if (r.chance(0.3)) {
            s.hasElse = true;
            s.blocks.push_back(Block{action()});
        }
        return s;
    }

    // Random insertion point: (block, position in 0..size)
    std::pair<Block*, int> spot(Block& root) {
        std::vector<Block*> blocks;
        collectBlocks(root, blocks);
        Block* b = blocks[r.below((int)blocks.size())];
        return {b, r.below((int)b->size() + 1)};
    }
};

using Note = std::string;
using OpFn = bool (*)(Block&, Gen&, Note&);

// ---------------------------------------------------------------- micro edits
bool opNumber(Block& b, Gen& g, Note& n) {
    std::vector<Expr*> all, nums;
    collectExprs(b, all);
    for (Expr* e : all) if (e->k == EK::Num) nums.push_back(e);
    if (nums.empty()) return false;
    Expr* e = nums[g.r.below((int)nums.size())];
    const int v = e->v;
    int nv;
    switch (g.r.below(5)) {
        case 0: nv = v + 1; break;
        case 1: nv = v - 1; break;
        case 2: {
            int step = 1 + g.r.below(std::max(1, std::abs(v) / 3 + 1));
            nv = g.r.chance(0.5) ? v + step : v - step;
            break;
        }
        case 3: nv = g.r.chance(0.5) ? v * 2 : v / 2; break;
        default: nv = g.r.below(2 * std::abs(v) + 11); break;
    }
    nv = std::max(0, std::min(1000, nv));
    if (nv == v) nv = v < 1000 ? v + 1 : v - 1;
    e->v = nv;
    n = "number " + std::to_string(v) + " -> " + std::to_string(nv);
    return true;
}

bool opCompare(Block& b, Gen& g, Note& n) {
    std::vector<Expr*> all, cmps;
    collectExprs(b, all);
    for (Expr* e : all) if (e->k == EK::Bin && isCompare(e->op)) cmps.push_back(e);
    if (cmps.empty()) return false;
    Expr* e = cmps[g.r.below((int)cmps.size())];
    static const Op ops[] = {Op::Eq, Op::Ne, Op::Lt, Op::Le, Op::Gt, Op::Ge};
    const std::string before = exprText(*e);
    Op nop;
    do nop = ops[g.r.below(6)]; while (nop == e->op);
    e->op = nop;
    n = "compare " + before + " -> " + exprText(*e);
    return true;
}

bool opArith(Block& b, Gen& g, Note& n) {
    std::vector<Expr*> all, cand;
    collectExprs(b, all);
    for (Expr* e : all)
        if (e->k == EK::Bin && !isCompare(e->op)) cand.push_back(e);
    if (cand.empty()) return false;
    Expr* e = cand[g.r.below((int)cand.size())];
    const std::string before = exprText(*e);
    switch (e->op) {
        case Op::Add: e->op = Op::Sub; break;
        case Op::Sub: e->op = Op::Add; break;
        case Op::Mul: e->op = Op::Div; break;
        case Op::Div: e->op = Op::Mul; break;
        case Op::Mod: e->op = Op::Div; break;
        case Op::And: e->op = Op::Or; break;
        case Op::Or: e->op = Op::And; break;
        default: return false;
    }
    n = "operator " + before + " -> " + exprText(*e);
    return true;
}

bool opConst(Block& b, Gen& g, Note& n) {
    std::vector<Expr*> all, cand;
    collectExprs(b, all);
    for (Expr* e : all) if (e->k == EK::Const) cand.push_back(e);
    const size_t plain = cand.size();
    if (g.build && g.types.size() > 1) { // with building on, a build can switch to another type in build_types
        std::vector<StmtRef> stmts;
        collectStmts(b, stmts);
        for (auto& r : stmts) {
            Stmt& s = r.get();
            if (s.k == SK::Act && s.act == ActKind::Build && !s.args.empty() && s.args[0].k == EK::Const)
                cand.push_back(&s.args[0]);
        }
    }
    if (cand.empty()) return false;
    const size_t pickIdx = (size_t)g.r.below((int)cand.size());
    Expr* e = cand[pickIdx];
    std::vector<const char*> cells = {"empty", "wall", "battery", "enemy", "mine", "turret"};
    if (g.has("charger")) cells.push_back("charger");
    if (g.has("smoke")) cells.push_back("smoke");
    if (g.has("snare")) cells.push_back("snare");
    if (g.has("bomb")) cells.push_back("bomb");
    if (g.has("harvester")) cells.push_back("harvester");
    static const char* dirs[] = {"north", "east", "south", "west"};
    const std::vector<std::string>& types = g.types;
    const std::string before = exprText(*e);
    if (pickIdx >= plain) {
        int nv;
        do nv = g.r.below((int)types.size()); while (types[nv] == e->name);
        *e = makeConst(types[nv].c_str());
        n = "constant " + before + " -> " + exprText(*e);
        return true;
    }
    const bool isDir = e->name == "north" || e->name == "east" || e->name == "south" || e->name == "west";
    const char* const* fam = isDir ? dirs : cells.data();
    const int famSize = isDir || !g.build ? 4 : (int)cells.size();
    int nv;
    do nv = g.r.below(famSize); while (std::string(fam[nv]) == e->name);
    *e = makeConst(fam[nv]);
    n = "constant " + before + " -> " + exprText(*e);
    return true;
}

bool opTurn(Block& b, Gen& g, Note& n) {
    std::vector<StmtRef> all, turns;
    collectStmts(b, all);
    for (auto& r : all) if (r.get().k == SK::Act && r.get().act == ActKind::Turn) turns.push_back(r);
    if (turns.empty()) return false;
    Stmt& s = turns[g.r.below((int)turns.size())].get();
    const std::string before = brief(s);
    int m;
    do m = g.r.range(1, 3); while (m == s.turnMode);
    s.turnMode = m;
    s.args.clear();
    n = "direction " + before + " -> " + brief(s);
    return true;
}

// ---------------------------------------------------------------- local edits
bool opInsertAction(Block& b, Gen& g, Note& n) {
    auto sp = g.spot(b);
    Stmt s = g.action();
    n = "insert " + brief(s);
    sp.first->insert(sp.first->begin() + sp.second, std::move(s));
    return true;
}

bool opDelete(Block& b, Gen& g, Note& n) {
    if (countStatements(b) <= 1) return false;
    std::vector<StmtRef> all;
    collectStmts(b, all);
    StmtRef r = all[g.r.below((int)all.size())];
    if (countStmt(r.get()) >= countStatements(b)) return false;
    n = "delete " + brief(r.get());
    r.block->erase(r.block->begin() + r.index);
    return true;
}

bool opWrap(Block& b, Gen& g, Note& n) {
    std::vector<StmtRef> all;
    collectStmts(b, all);
    if (all.empty()) return false;
    StmtRef r = all[g.r.below((int)all.size())];
    Stmt w;
    w.k = SK::If;
    w.args.push_back(g.cond());
    n = "wrap " + brief(r.get()) + " in if " + exprText(w.args[0]);
    w.blocks.push_back(Block{std::move(r.get())});
    r.get() = std::move(w);
    return true;
}

bool opReplaceAction(Block& b, Gen& g, Note& n) {
    std::vector<StmtRef> all, acts;
    collectStmts(b, all);
    for (auto& r : all) if (r.get().k == SK::Act) acts.push_back(r);
    if (acts.empty()) return false;
    Stmt& s = acts[g.r.below((int)acts.size())].get();
    Stmt ns = g.action();
    if (brief(ns) == brief(s)) return false;
    n = "replace " + brief(s) + " with " + brief(ns);
    s = std::move(ns);
    return true;
}

bool opSwap(Block& b, Gen& g, Note& n) {
    std::vector<Block*> blocks, cand;
    collectBlocks(b, blocks);
    for (Block* x : blocks) if (x->size() >= 2) cand.push_back(x);
    if (cand.empty()) return false;
    Block* x = cand[g.r.below((int)cand.size())];
    int i = g.r.below((int)x->size() - 1);
    n = "swap " + brief((*x)[i]) + " and " + brief((*x)[i + 1]);
    std::swap((*x)[i], (*x)[i + 1]);
    return true;
}

bool opAssign(Block& b, Gen& g, Note& n) {
    auto sp = g.spot(b);
    Stmt s = g.assign();
    n = "insert " + brief(s);
    sp.first->insert(sp.first->begin() + sp.second, std::move(s));
    return true;
}

// ---------------------------------------------------------------- macro edits
bool opDuplicate(Block& b, Gen& g, Note& n) {
    std::vector<StmtRef> all;
    collectStmts(b, all);
    if (all.empty()) return false;
    Stmt copy = all[g.r.below((int)all.size())].get();
    auto sp = g.spot(b);
    n = "duplicate " + brief(copy);
    sp.first->insert(sp.first->begin() + sp.second, std::move(copy));
    return true;
}

bool opSwapBranches(Block& b, Gen& g, Note& n) {
    std::vector<StmtRef> all, ifs;
    collectStmts(b, all);
    for (auto& r : all) {
        const Stmt& s = r.get();
        if (s.k == SK::If && (s.args.size() >= 2 || s.hasElse)) ifs.push_back(r);
    }
    if (ifs.empty()) return false;
    Stmt& s = ifs[g.r.below((int)ifs.size())].get();
    if (s.args.size() >= 2) {
        int i = g.r.below((int)s.args.size()), j;
        do j = g.r.below((int)s.args.size()); while (j == i);
        n = "reorder branches if " + exprText(s.args[i]) + " / " + exprText(s.args[j]);
        std::swap(s.args[i], s.args[j]);
        std::swap(s.blocks[i], s.blocks[j]);
    } else { // single branch + else: flip them
        n = "flip if/else on " + exprText(s.args[0]);
        s.args[0] = makeNot(std::move(s.args[0]));
        std::swap(s.blocks[0], s.blocks[1]);
    }
    return true;
}

bool opWrapWhile(Block& b, Gen& g, Note& n) {
    std::vector<Block*> blocks, cand;
    collectBlocks(b, blocks);
    for (Block* x : blocks) if (!x->empty()) cand.push_back(x);
    if (cand.empty()) return false;
    Block* x = cand[g.r.below((int)cand.size())];
    int start = g.r.below((int)x->size());
    int len = std::min((int)x->size() - start, g.r.range(1, 3));
    Stmt w;
    w.k = SK::While;
    w.args.push_back(g.cond());
    Block body(std::make_move_iterator(x->begin() + start), std::make_move_iterator(x->begin() + start + len));
    x->erase(x->begin() + start, x->begin() + start + len);
    if (!hasAction(body)) body.push_back(g.action()); // every loop pass should spend a tick
    n = "loop " + std::to_string(len) + " statement(s) while " + exprText(w.args[0]);
    w.blocks.push_back(std::move(body));
    x->insert(x->begin() + start, std::move(w));
    return true;
}

bool opScanAtCheck(Block& b, Gen& g, Note& n) {
    auto sp = g.spot(b);
    Stmt scan = g.scanAt();
    Stmt check;
    check.k = SK::If;
    check.args.push_back(makeBin(Op::Eq, makeSense(S_SEEN), g.cell()));
    Block body{g.action()};
    if (g.r.chance(0.4)) body.push_back(g.action());
    check.blocks.push_back(std::move(body));
    n = "add " + brief(scan) + " + check if " + exprText(check.args[0]);
    sp.first->insert(sp.first->begin() + sp.second, std::move(check));
    sp.first->insert(sp.first->begin() + sp.second, std::move(scan));
    return true;
}

bool opInsertIf(Block& b, Gen& g, Note& n) {
    auto sp = g.spot(b);
    Stmt s = g.ifBlock();
    n = "add block " + brief(s);
    sp.first->insert(sp.first->begin() + sp.second, std::move(s));
    return true;
}

bool opUnwrap(Block& b, Gen& g, Note& n) {
    std::vector<StmtRef> all, cand;
    collectStmts(b, all);
    for (auto& r : all) if (r.get().k == SK::If || r.get().k == SK::While) cand.push_back(r);
    if (cand.empty()) return false;
    StmtRef r = cand[g.r.below((int)cand.size())];
    Stmt s = std::move(r.get());
    Block keep = std::move(s.blocks[g.r.below((int)s.blocks.size())]);
    n = "unwrap " + brief(s);
    r.block->erase(r.block->begin() + r.index);
    r.block->insert(r.block->begin() + r.index, std::make_move_iterator(keep.begin()), std::make_move_iterator(keep.end()));
    return true;
}

bool opDeleteCompound(Block& b, Gen& g, Note& n) {
    std::vector<StmtRef> all, cand;
    collectStmts(b, all);
    for (auto& r : all) if (r.get().k == SK::If || r.get().k == SK::While) cand.push_back(r);
    if (cand.empty()) return false;
    StmtRef r = cand[g.r.below((int)cand.size())];
    if (countStmt(r.get()) >= countStatements(b)) return false;
    n = "delete block " + brief(r.get());
    r.block->erase(r.block->begin() + r.index);
    return true;
}

struct WeightedOp { OpFn fn; double w; };

const std::vector<WeightedOp>& opsFor(Tier t) {
    static const std::vector<WeightedOp> micro = {
        {opNumber, 5}, {opCompare, 2}, {opArith, 1}, {opConst, 2}, {opTurn, 2}};
    static const std::vector<WeightedOp> local = {
        {opInsertAction, 4}, {opDelete, 3}, {opWrap, 3}, {opReplaceAction, 3}, {opSwap, 2}, {opAssign, 1},
        {opNumber, 1}};
    static const std::vector<WeightedOp> macro = {
        {opDuplicate, 2}, {opSwapBranches, 2}, {opWrapWhile, 1.5}, {opScanAtCheck, 1.5}, {opInsertIf, 3},
        {opUnwrap, 1.5}, {opDeleteCompound, 1}, {opInsertAction, 2}, {opDelete, 2}, {opWrap, 2},
        {opReplaceAction, 1}, {opNumber, 1}};
    return t == Tier::Micro ? micro : t == Tier::Local ? local : macro;
}

bool applyOne(Tier t, Block& b, Gen& g, Note& n) {
    const auto& ops = opsFor(t);
    double total = 0;
    for (auto& o : ops) total += o.w;
    double u = g.r.unit() * total;
    for (auto& o : ops) {
        if (u < o.w) return o.fn(b, g, n);
        u -= o.w;
    }
    return ops.back().fn(b, g, n);
}

} // namespace

bool mutate(const Block& parent, Tier tier, Rng& rng, const MutateLimits& lim, Block& out, std::string& summary,
            Program* outProg) {
    if (tier == Tier::Clone) {
        out = parent;
        if (outProg) { CompileError e; compileAst(out, *outProg, e); }
        summary = "clone";
        return true;
    }
    const std::string parentText = printScript(parent);
    Gen g(rng);
    g.build = lim.build;
    if (!lim.buildTypes.empty()) g.types = lim.buildTypes;
    for (int attempt = 0; attempt < lim.attempts; ++attempt) {
        Block m = parent;
        g.refresh(m);
        const int edits = tier == Tier::Micro ? 1 : tier == Tier::Local ? rng.range(1, 2) : rng.range(3, 5);
        std::vector<Note> notes;
        for (int tries = 0; (int)notes.size() < edits && tries < edits * 12; ++tries) {
            Note n;
            if (applyOne(tier, m, g, n)) {
                notes.push_back(std::move(n));
                g.refresh(m);
            }
        }
        if ((int)notes.size() < edits || m.empty()) continue;
        if (countStatements(m) > lim.maxStatements || blockDepth(m) > lim.maxDepth) continue;
        Program p;
        CompileError e;
        if (!compileAst(m, p, e)) continue; // e.g. a moved 'break' left its loop
        if (printScript(m) == parentText) continue;
        out = std::move(m);
        if (outProg) *outProg = std::move(p);
        summary.clear();
        for (size_t i = 0; i < notes.size(); ++i) summary += (i ? "; " : "") + notes[i];
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- simplifications
std::vector<Simplification> simplifications(const Block& root) {
    std::vector<Simplification> out;
    const std::string rootText = printScript(root);
    const int total = countStatements(root);
    // Statements are addressed by their position in a pre-order walk, so each
    // candidate is built on a fresh copy of the script.
    Block probe = root;
    std::vector<StmtRef> refs;
    collectStmts(probe, refs);
    auto add = [&](Block&& m, std::string what) {
        if (m.empty() || !hasAction(m)) return;
        Program p;
        CompileError e;
        if (!compileAst(m, p, e)) return;
        if (printScript(m) == rootText) return;
        Simplification s;
        s.removed = total - countStatements(m);
        s.what = std::move(what);
        s.ast = std::move(m);
        s.prog = std::move(p);
        out.push_back(std::move(s));
    };
    for (size_t k = 0; k < refs.size(); ++k) {
        const Stmt& orig = refs[k].get();
        const std::string b = brief(orig);
        { // delete the statement (with everything inside it)
            Block m = root;
            std::vector<StmtRef> r;
            collectStmts(m, r);
            r[k].block->erase(r[k].block->begin() + r[k].index);
            add(std::move(m), (orig.blocks.empty() ? "delete " : "delete block ") + b);
        }
        if (orig.k != SK::If && orig.k != SK::While) continue;
        for (size_t br = 0; br < orig.blocks.size(); ++br) { // keep only one body
            Block m = root;
            std::vector<StmtRef> r;
            collectStmts(m, r);
            Block keep = r[k].get().blocks[br];
            Block& host = *r[k].block;
            const int at = r[k].index;
            host.erase(host.begin() + at);
            host.insert(host.begin() + at, keep.begin(), keep.end());
            add(std::move(m), "unwrap " + b);
        }
        if (orig.k == SK::If && orig.hasElse) { // drop the else part
            Block m = root;
            std::vector<StmtRef> r;
            collectStmts(m, r);
            Stmt& s = r[k].get();
            s.blocks.pop_back();
            s.hasElse = false;
            add(std::move(m), "drop else of " + b);
        }
        const size_t conds = orig.args.size();
        if (orig.k == SK::If && conds >= 2) { // drop one if/elif branch, the rest stays
            for (size_t br = 0; br < conds; ++br) {
                Block m = root;
                std::vector<StmtRef> r;
                collectStmts(m, r);
                Stmt& s = r[k].get();
                s.args.erase(s.args.begin() + br);
                s.blocks.erase(s.blocks.begin() + br);
                add(std::move(m), "drop branch " + std::to_string(br + 1) + " of " + b);
            }
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const Simplification& a, const Simplification& b) { return a.removed > b.removed; });
    return out;
}

} // namespace gb
