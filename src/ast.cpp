#include "ast.hpp"

#include <algorithm>
#include <cctype>

namespace gb {

namespace {
struct NamedValue { const char* name; int value; };

const NamedValue kSenses[] = {
    {"x", S_X}, {"y", S_Y}, {"dir", S_DIR}, {"energy", S_ENERGY},
    {"seen", S_SEEN}, {"seen_dir", S_SEEN_DIR}, {"ok", S_ACT_OK},
    {"attacked", S_ATTACKED}, {"hit_dir", S_HIT_DIR},
    {"tick", S_TICK}, {"alive", S_ALIVE},
    {"width", S_WIDTH}, {"height", S_HEIGHT}, {"maxenergy", S_MAXENERGY},
    {"tripx", S_TRIPX}, {"tripy", S_TRIPY}, {"clone", S_CLONE}, {"isshielded", S_ISSHIELDED}};

const NamedValue kConsts[] = {
    {"empty", 0}, {"wall", 1}, {"battery", 2}, {"enemy", 3}, {"mine", 4}, {"turret", 5},
    {"decoy", 6}, {"charger", 7}, {"tripwire", 8}, {"smoke", 9}, {"portal", 10},
    {"shockwave", 11}, {"snare", 12}, {"bomb", 13}, {"harvester", 14}, {"harvestor", 14}, {"shield", 15},
    {"north", 0}, {"east", 1}, {"south", 2}, {"west", 3}};
} // namespace

const char* senseName(int id) {
    for (auto& s : kSenses) if (s.value == id) return s.name;
    return "?";
}

int findSense(const std::string& n) {
    for (auto& s : kSenses) if (n == s.name) return s.value;
    return -1;
}

bool findConst(const std::string& n, int& v) {
    for (auto& c : kConsts) if (n == c.name) { v = c.value; return true; }
    return false;
}

// ---- builders ----
Expr makeNum(int v) { Expr e; e.k = EK::Num; e.v = v; return e; }
Expr makeSense(int id) { Expr e; e.k = EK::Sense; e.v = id; e.name = senseName(id); return e; }
Expr makeConst(const char* n) {
    Expr e; e.k = EK::Const; e.name = n;
    findConst(e.name, e.v);
    return e;
}
Expr makeVar(const std::string& n) { Expr e; e.k = EK::Var; e.name = n; return e; }
Expr makeBin(Op op, Expr a, Expr b) {
    Expr e; e.k = EK::Bin; e.op = op;
    e.kids.push_back(std::move(a));
    e.kids.push_back(std::move(b));
    return e;
}
Expr makeNot(Expr a) { Expr e; e.k = EK::Not; e.kids.push_back(std::move(a)); return e; }
Expr makeCall(Op fn, Expr a) { Expr e; e.k = EK::Call; e.op = fn; e.kids.push_back(std::move(a)); return e; }
Stmt makeAct(ActKind k) { Stmt s; s.k = SK::Act; s.act = k; return s; }
Stmt makeAct(ActKind k, Expr arg) { Stmt s = makeAct(k); s.args.push_back(std::move(arg)); return s; }

// ---- metrics ----
int countStatements(const Block& b) {
    int n = 0;
    for (auto& s : b) {
        ++n;
        for (auto& inner : s.blocks) n += countStatements(inner);
    }
    return n;
}

int blockDepth(const Block& b) {
    int d = 0;
    for (auto& s : b)
        for (auto& inner : s.blocks) d = std::max(d, blockDepth(inner));
    return d + 1;
}

// ---- printer ----
namespace {

int prec(const Expr& e) {
    switch (e.k) {
        case EK::Bin:
            switch (e.op) {
                case Op::Or: return 1;
                case Op::And: return 2;
                case Op::Eq: case Op::Ne: case Op::Lt: case Op::Le: case Op::Gt: case Op::Ge: return 4;
                case Op::Add: case Op::Sub: return 5;
                default: return 6; // Mul Div Mod
            }
        case EK::Not: return 3;
        case EK::Neg: return 7;
        case EK::Num: return e.v < 0 ? 7 : 8;
        default: return 8;
    }
}

const char* opText(Op op) {
    switch (op) {
        case Op::Add: return "+"; case Op::Sub: return "-"; case Op::Mul: return "*";
        case Op::Div: return "/"; case Op::Mod: return "%";
        case Op::Eq: return "=="; case Op::Ne: return "!="; case Op::Lt: return "<";
        case Op::Le: return "<="; case Op::Gt: return ">"; case Op::Ge: return ">=";
        case Op::And: return "and"; case Op::Or: return "or";
        case Op::Rand: return "rand"; case Op::Abs: return "abs"; case Op::Min: return "min";
        case Op::Max: return "max"; case Op::Dist: return "dist";
        default: return "?";
    }
}

std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

std::string ex(const Expr& e, int minPrec);

std::string raw(const Expr& e) {
    switch (e.k) {
        case EK::Num: return std::to_string(e.v);
        case EK::Var: return e.name;
        case EK::Sense: return e.name;
        case EK::Const: return upper(e.name);
        case EK::Mem: return "mem[" + ex(e.kids[0], 0) + "]";
        case EK::Neg: return "-" + ex(e.kids[0], 7);
        case EK::Not: return "not " + ex(e.kids[0], 3);
        case EK::Bin: {
            int p = prec(e);
            return ex(e.kids[0], p) + " " + opText(e.op) + " " + ex(e.kids[1], p + 1);
        }
        case EK::Call: {
            std::string s = std::string(opText(e.op)) + "(";
            for (size_t i = 0; i < e.kids.size(); ++i) s += (i ? ", " : "") + ex(e.kids[i], 0);
            return s + ")";
        }
    }
    return "?";
}

std::string ex(const Expr& e, int minPrec) {
    std::string s = raw(e);
    return prec(e) < minPrec ? "(" + s + ")" : s;
}

void printBlock(const Block& b, int indent, std::string& out);

void printStmt(const Stmt& s, int indent, std::string& out) {
    const std::string pad(indent * 2, ' ');
    switch (s.k) {
        case SK::Act:
            out += pad;
            switch (s.act) {
                case ActKind::Idle: out += "wait"; break;
                case ActKind::Move: out += "move"; break;
                case ActKind::Defend: out += "defend"; break;
                case ActKind::Refuel: out += "refuel"; break;
                case ActKind::Turn:
                    if (s.turnMode == 1) out += "turn left";
                    else if (s.turnMode == 2) out += "turn right";
                    else if (s.turnMode == 3) out += "turn back";
                    else out += "turn " + ex(s.args[0], 0);
                    break;
                case ActKind::ScanAhead: out += "scan ahead " + ex(s.args[0], 0); break;
                case ActKind::Build:
                    if (s.args[0].k == EK::Const) out += "build " + s.args[0].name; // "build wall", lower case like the docs
                    else out += "build " + ex(s.args[0], 0);
                    break;
                case ActKind::ScanAt: out += "scan at " + ex(s.args[0], 0) + ", " + ex(s.args[1], 0); break;
                case ActKind::Attack:
                    if (s.args[0].k == EK::Num && s.args[0].v == 1) out += "attack";
                    else out += "attack ahead " + ex(s.args[0], 0);
                    break;
            }
            out += "\n";
            break;
        case SK::Assign: out += pad + s.var + " = " + ex(s.args[0], 0) + "\n"; break;
        case SK::MemSet: out += pad + "mem[" + ex(s.args[0], 0) + "] = " + ex(s.args[1], 0) + "\n"; break;
        case SK::Break: out += pad + "break\n"; break;
        case SK::While:
            out += pad + "while " + ex(s.args[0], 0) + "\n";
            printBlock(s.blocks[0], indent + 1, out);
            out += pad + "end\n";
            break;
        case SK::If:
            for (size_t i = 0; i < s.args.size(); ++i) {
                out += pad + (i ? "elif " : "if ") + ex(s.args[i], 0) + " then\n";
                printBlock(s.blocks[i], indent + 1, out);
            }
            if (s.hasElse) {
                out += pad + "else\n";
                printBlock(s.blocks.back(), indent + 1, out);
            }
            out += pad + "end\n";
            break;
    }
}

void printBlock(const Block& b, int indent, std::string& out) {
    for (auto& s : b) printStmt(s, indent, out);
}

} // namespace

std::string printScript(const Block& ast) {
    std::string out;
    printBlock(ast, 0, out);
    return out;
}

} // namespace gb
