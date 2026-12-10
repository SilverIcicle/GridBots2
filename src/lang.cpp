// Lexer, parser (source -> AST) and code generator (AST -> bytecode).
#include "ast.hpp"
#include "lang.hpp"

#include <cctype>
#include <cstring>
#include <map>
#include <set>

namespace gb {
namespace {

enum class T { Num, Ident, Op, Newline, End };

struct Tok {
    T t;
    std::string s;
    int n;
    int line;
};

std::vector<Tok> lex(const std::string& src) {
    std::vector<Tok> out;
    int line = 1;
    size_t i = 0;
    auto push = [&](T t, std::string s, int n = 0) { out.push_back({t, std::move(s), n, line}); };
    while (i < src.size()) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\n') { push(T::Newline, "\n"); ++line; ++i; continue; }
        if (c == ';') { push(T::Newline, ";"); ++i; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
        if (c == '#') { while (i < src.size() && src[i] != '\n') ++i; continue; }
        if (std::isdigit(c)) {
            long long v = 0;
            while (i < src.size() && std::isdigit((unsigned char)src[i])) {
                v = v * 10 + (src[i] - '0');
                if (v > 1000000000LL) throw CompileError{line, "number too large"};
                ++i;
            }
            push(T::Num, "", (int)v);
            continue;
        }
        if (std::isalpha(c) || c == '_') {
            std::string s;
            while (i < src.size() && (std::isalnum((unsigned char)src[i]) || src[i] == '_'))
                s += (char)std::tolower((unsigned char)src[i++]);
            push(T::Ident, s);
            continue;
        }
        std::string two = src.substr(i, 2);
        if (two == "==" || two == "!=" || two == "<=" || two == ">=") { push(T::Op, two); i += 2; continue; }
        if (c != 0 && std::strchr("+-*/%<>=()[],", c)) { push(T::Op, std::string(1, (char)c)); ++i; continue; }
        throw CompileError{line, std::string("unexpected character '") + (char)c + "'"};
    }
    push(T::Newline, "\n");
    push(T::End, "");
    return out;
}

bool isKeyword(const std::string& s) {
    static const std::set<std::string> k = {
        "if", "then", "else", "elif", "end", "while", "break", "and", "or", "not",
        "move", "turn", "scan", "attack", "defend", "refuel", "build", "wait",
        "left", "right", "back", "ahead", "forward", "at",
        "mem", "rand", "abs", "min", "max", "dist"};
    return k.count(s) > 0;
}

// ---------------------------------------------------------------- parser
struct Parser {
    std::vector<Tok> t;
    size_t p = 0;
    int depth = 0;
    int loops = 0;

    const Tok& cur() const { return t[p]; }
    [[noreturn]] void fail(const std::string& m, int line = -1) const {
        throw CompileError{line < 0 ? cur().line : line, m};
    }
    std::string tokText() const {
        const Tok& k = cur();
        switch (k.t) {
            case T::Num: return std::to_string(k.n);
            case T::Newline: return "end of line";
            case T::End: return "end of file";
            default: return "'" + k.s + "'";
        }
    }
    bool isNL() const { return cur().t == T::Newline || cur().t == T::End; }
    bool isOp(const char* s) const { return cur().t == T::Op && cur().s == s; }
    bool isKw(const char* s) const { return cur().t == T::Ident && cur().s == s; }
    bool acceptOp(const char* s) { if (isOp(s)) { ++p; return true; } return false; }
    bool acceptKw(const char* s) { if (isKw(s)) { ++p; return true; } return false; }
    void expectOp(const char* s) { if (!acceptOp(s)) fail(std::string("expected '") + s + "' but found " + tokText()); }
    void expectKw(const char* s) { if (!acceptKw(s)) fail(std::string("expected '") + s + "' but found " + tokText()); }
    void skipNL() { while (cur().t == T::Newline) ++p; }

    // ---- expressions ----
    Expr expr() { return orExpr(); }
    Expr orExpr() {
        Expr a = andExpr();
        while (acceptKw("or")) { Expr b = andExpr(); a = makeBin(Op::Or, std::move(a), std::move(b)); }
        return a;
    }
    Expr andExpr() {
        Expr a = notExpr();
        while (acceptKw("and")) { Expr b = notExpr(); a = makeBin(Op::And, std::move(a), std::move(b)); }
        return a;
    }
    Expr notExpr() {
        if (acceptKw("not")) {
            if (++depth > 40) fail("expression nested too deeply");
            Expr e = makeNot(notExpr());
            --depth;
            return e;
        }
        return cmpExpr();
    }
    Expr cmpExpr() {
        Expr a = addExpr();
        for (;;) {
            Op op;
            if (isOp("==")) op = Op::Eq;
            else if (isOp("!=")) op = Op::Ne;
            else if (isOp("<")) op = Op::Lt;
            else if (isOp("<=")) op = Op::Le;
            else if (isOp(">")) op = Op::Gt;
            else if (isOp(">=")) op = Op::Ge;
            else return a;
            ++p;
            Expr b = addExpr();
            a = makeBin(op, std::move(a), std::move(b));
        }
    }
    Expr addExpr() {
        Expr a = mulExpr();
        for (;;) {
            Op op;
            if (isOp("+")) op = Op::Add;
            else if (isOp("-")) op = Op::Sub;
            else return a;
            ++p;
            Expr b = mulExpr();
            a = makeBin(op, std::move(a), std::move(b));
        }
    }
    Expr mulExpr() {
        Expr a = unary();
        for (;;) {
            Op op;
            if (isOp("*")) op = Op::Mul;
            else if (isOp("/")) op = Op::Div;
            else if (isOp("%")) op = Op::Mod;
            else return a;
            ++p;
            Expr b = unary();
            a = makeBin(op, std::move(a), std::move(b));
        }
    }
    Expr unary() {
        if (acceptOp("-")) {
            if (++depth > 40) fail("expression nested too deeply");
            Expr e;
            e.k = EK::Neg;
            e.kids.push_back(unary());
            --depth;
            return e;
        }
        return primary();
    }
    Expr primary() {
        if (++depth > 40) fail("expression nested too deeply");
        const Tok k = cur();
        Expr e;
        if (k.t == T::Num) {
            ++p;
            e = makeNum(k.n);
        } else if (acceptOp("(")) {
            e = expr();
            expectOp(")");
        } else if (k.t == T::Ident) {
            const std::string s = k.s;
            ++p;
            int cv = 0;
            if (s == "rand" || s == "abs") {
                expectOp("(");
                e = makeCall(s == "rand" ? Op::Rand : Op::Abs, expr());
                expectOp(")");
            } else if (s == "min" || s == "max" || s == "dist") {
                expectOp("(");
                e.k = EK::Call;
                e.op = s == "min" ? Op::Min : s == "max" ? Op::Max : Op::Dist;
                e.kids.push_back(expr());
                expectOp(",");
                e.kids.push_back(expr());
                expectOp(")");
            } else if (s == "mem") {
                expectOp("[");
                e.k = EK::Mem;
                e.kids.push_back(expr());
                expectOp("]");
            } else if (findConst(s, cv)) {
                e = makeConst(s.c_str());
            } else if (findSense(s) >= 0) {
                e = makeSense(findSense(s));
            } else if (isKeyword(s)) {
                fail("unexpected '" + s + "'", k.line);
            } else {
                e = makeVar(s);
            }
        } else {
            fail("expected a value but found " + tokText());
        }
        --depth;
        return e;
    }

    // ---- statements ----
    int stmtDepth = 0;
    Block block() {
        if (++stmtDepth > 64) fail("blocks nested too deeply");
        Block b;
        for (;;) {
            skipNL();
            if (cur().t == T::End || isKw("end") || isKw("else") || isKw("elif")) { --stmtDepth; return b; }
            b.push_back(statement());
            if (!isNL()) fail("unexpected " + tokText() + " after command");
        }
    }

    Stmt ifStmt(int line) {
        Stmt s;
        s.k = SK::If;
        s.line = line;
        s.args.push_back(expr());
        acceptKw("then");
        if (!isNL()) { // single-line form: if cond then <statement>
            s.blocks.push_back(Block{statement()});
            return s;
        }
        s.blocks.push_back(block());
        while (acceptKw("elif")) {
            s.args.push_back(expr());
            acceptKw("then");
            if (!isNL()) fail("put the commands for 'elif' on the following lines");
            s.blocks.push_back(block());
        }
        if (acceptKw("else")) {
            s.hasElse = true;
            s.blocks.push_back(block());
        }
        expectKw("end");
        return s;
    }

    Stmt whileStmt(int line) {
        Stmt s;
        s.k = SK::While;
        s.line = line;
        s.args.push_back(expr());
        ++loops;
        s.blocks.push_back(block());
        --loops;
        expectKw("end");
        return s;
    }

    Stmt action(ActKind k, int line) {
        Stmt s = makeAct(k);
        s.line = line;
        return s;
    }

    Stmt statement() {
        const Tok k = cur();
        if (k.t != T::Ident) fail("expected a command but found " + tokText());
        const std::string s = k.s;
        const int line = k.line;
        ++p;
        if (s == "if") return ifStmt(line);
        if (s == "while") return whileStmt(line);
        if (s == "break") {
            if (loops == 0) fail("'break' outside of a loop", line);
            Stmt st;
            st.k = SK::Break;
            st.line = line;
            return st;
        }
        if (s == "move") return action(ActKind::Move, line);
        if (s == "wait") return action(ActKind::Idle, line);
        if (s == "defend") return action(ActKind::Defend, line);
        if (s == "refuel") return action(ActKind::Refuel, line);
        if (s == "turn") {
            Stmt st = action(ActKind::Turn, line);
            if (acceptKw("left")) st.turnMode = 1;
            else if (acceptKw("right")) st.turnMode = 2;
            else if (acceptKw("back")) st.turnMode = 3;
            else {
                if (isNL()) fail("'turn' needs a direction (left, right, back, or a value like NORTH)");
                st.args.push_back(expr());
            }
            return st;
        }
        if (s == "scan") {
            if (acceptKw("at")) {
                Stmt st = action(ActKind::ScanAt, line);
                st.args.push_back(expr());
                expectOp(",");
                st.args.push_back(expr());
                return st;
            }
            Stmt st = action(ActKind::ScanAhead, line);
            if (!acceptKw("ahead")) acceptKw("forward");
            st.args.push_back(isNL() ? makeNum(1) : expr());
            return st;
        }
        if (s == "build") { // build wall (the type is a value, so later types such as mines fit in)
            Stmt st = action(ActKind::Build, line);
            if (isNL()) fail("'build' needs a type, for example: build wall");
            st.args.push_back(expr());
            return st;
        }
        if (s == "attack") {
            Stmt st = action(ActKind::Attack, line);
            if (!acceptKw("ahead")) acceptKw("forward");
            st.args.push_back(isNL() ? makeNum(1) : expr());
            return st;
        }
        if (s == "mem") {
            Stmt st;
            st.k = SK::MemSet;
            st.line = line;
            expectOp("[");
            st.args.push_back(expr());
            expectOp("]");
            expectOp("=");
            st.args.push_back(expr());
            return st;
        }
        int cv = 0;
        if (findConst(s, cv) || findSense(s) >= 0) fail("'" + s + "' is read-only", line);
        if (isKeyword(s)) fail("unexpected '" + s + "'", line);
        if (!acceptOp("=")) fail("unknown command '" + s + "'", line);
        Stmt st;
        st.k = SK::Assign;
        st.line = line;
        st.var = s;
        st.args.push_back(expr());
        return st;
    }

    Block run() {
        Block b = block();
        if (cur().t != T::End) fail("unexpected " + tokText());
        return b;
    }
};

// ---------------------------------------------------------------- code generator
struct Codegen {
    Program& prog;
    std::map<std::string, int> vars;
    std::vector<std::vector<int>> breaks;
    int line = 0;

    explicit Codegen(Program& p) : prog(p) {}

    [[noreturn]] void fail(const std::string& m) const { throw CompileError{line, m}; }
    int here() const { return (int)prog.code.size(); }
    int emit(Op op, int a = 0, int b = 0) {
        if (here() >= kMaxCode) fail("program too large");
        prog.code.push_back({op, (uint8_t)b, (uint16_t)(line > 65535 ? 65535 : line), (int32_t)a});
        return here() - 1;
    }
    int varIndex(const std::string& name) {
        auto it = vars.find(name);
        if (it != vars.end()) return it->second;
        if ((int)vars.size() >= kMaxVars) fail("too many variables (max 32)");
        int idx = (int)vars.size();
        vars[name] = idx;
        return idx;
    }

    void expr(const Expr& e) {
        switch (e.k) {
            case EK::Num: emit(Op::Push, e.v); break;
            case EK::Const: emit(Op::Push, e.v); break;
            case EK::Var: emit(Op::LoadVar, varIndex(e.name)); break;
            case EK::Sense: emit(Op::LoadSense, e.v); break;
            case EK::Mem: expr(e.kids[0]); emit(Op::LoadMem); break;
            case EK::Neg: expr(e.kids[0]); emit(Op::Neg); break;
            case EK::Not: expr(e.kids[0]); emit(Op::Not); break;
            case EK::Bin: expr(e.kids[0]); expr(e.kids[1]); emit(e.op); break;
            case EK::Call: for (auto& k : e.kids) expr(k); emit(e.op); break;
        }
    }

    void block(const Block& b) { for (auto& s : b) stmt(s); }

    void stmt(const Stmt& s) {
        line = s.line;
        switch (s.k) {
            case SK::Act:
                switch (s.act) {
                    case ActKind::Turn:
                        if (s.turnMode == 0) { expr(s.args[0]); emit(Op::Act, (int)ActKind::Turn, 0); }
                        else emit(Op::Act, (int)ActKind::Turn, s.turnMode);
                        break;
                    case ActKind::ScanAhead:
                    case ActKind::Attack:
                    case ActKind::Build:
                        expr(s.args[0]);
                        emit(Op::Act, (int)s.act);
                        break;
                    case ActKind::ScanAt:
                        expr(s.args[0]);
                        expr(s.args[1]);
                        emit(Op::Act, (int)s.act);
                        break;
                    default:
                        emit(Op::Act, (int)s.act);
                        break;
                }
                break;
            case SK::Assign: {
                expr(s.args[0]);
                int idx = varIndex(s.var);
                emit(Op::StoreVar, idx);
                break;
            }
            case SK::MemSet:
                expr(s.args[0]);
                expr(s.args[1]);
                emit(Op::StoreMem);
                break;
            case SK::Break:
                if (breaks.empty()) fail("'break' outside of a loop");
                breaks.back().push_back(emit(Op::Jmp));
                break;
            case SK::While: {
                int top = here();
                expr(s.args[0]);
                int jz = emit(Op::Jz);
                breaks.emplace_back();
                block(s.blocks[0]);
                line = s.line;
                emit(Op::Jmp, top);
                prog.code[jz].a = here();
                for (int b : breaks.back()) prog.code[b].a = here();
                breaks.pop_back();
                break;
            }
            case SK::If: {
                const size_t n = s.args.size();
                std::vector<int> ends;
                for (size_t i = 0; i < n; ++i) {
                    line = s.line;
                    expr(s.args[i]);
                    int jz = emit(Op::Jz);
                    block(s.blocks[i]);
                    if (i + 1 < n || s.hasElse) ends.push_back(emit(Op::Jmp));
                    prog.code[jz].a = here();
                }
                if (s.hasElse) block(s.blocks.back());
                for (int j : ends) prog.code[j].a = here();
                break;
            }
        }
    }
};

} // namespace

bool parse(const std::string& source, Block& out, CompileError& err) {
    out.clear();
    try {
        Parser ps;
        ps.t = lex(source);
        out = ps.run();
        return true;
    } catch (const CompileError& e) {
        err = e;
        out.clear();
        return false;
    }
}

bool compileAst(const Block& ast, Program& out, CompileError& err) {
    out = Program();
    try {
        Codegen cg(out);
        cg.block(ast);
        out.varNames.assign(cg.vars.size(), "");
        for (auto& kv : cg.vars) out.varNames[kv.second] = kv.first;
        return true;
    } catch (const CompileError& e) {
        err = e;
        out = Program();
        return false;
    }
}

bool compile(const std::string& source, Program& out, CompileError& err) {
    Block ast;
    if (!parse(source, ast, err)) { out = Program(); return false; }
    return compileAst(ast, out, err);
}

} // namespace gb
