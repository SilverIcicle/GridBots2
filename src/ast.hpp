// Syntax tree for GridBots scripts.
//
// source --parse--> Block --compileAst--> Program (bytecode for the VM)
//                   Block --printScript--> source (canonical, readable)
//
// Evolution mutates the Block and prints it, so every mutant is a normal,
// human-readable .gb script that can be loaded in the GUI or edited by hand.
#pragma once
#include "lang.hpp"

#include <string>
#include <vector>

namespace gb {

enum class EK : uint8_t {
    Num,   // v = value
    Var,   // name
    Sense, // v = Sense id, name
    Const, // v = value, name (enemy, north, ...)
    Mem,   // kids[0] = index
    Neg,   // kids[0]
    Not,   // kids[0]
    Bin,   // op = Add..Or, kids[0] op kids[1]
    Call   // op = Rand/Abs/Min/Max/Dist, kids = arguments
};

struct Expr {
    EK k = EK::Num;
    Op op = Op::Add;
    int32_t v = 0;
    std::string name;
    std::vector<Expr> kids;
};

enum class SK : uint8_t { Act, Assign, MemSet, If, While, Break };

struct Stmt {
    SK k = SK::Act;
    ActKind act = ActKind::Idle;
    int turnMode = 0;       // Turn: 0 = direction expression in args[0], 1 left, 2 right, 3 back
    std::string var;        // Assign: target variable
    // Act: action arguments. Assign: [value]. MemSet: [index, value].
    // If: one condition per branch. While: [condition].
    std::vector<Expr> args;
    // If: one block per branch, then the else block when hasElse. While: [body].
    std::vector<std::vector<Stmt>> blocks;
    bool hasElse = false;
    int line = 0;
};

using Block = std::vector<Stmt>;

bool parse(const std::string& source, Block& out, CompileError& err);
bool compileAst(const Block& ast, Program& out, CompileError& err);
std::string printScript(const Block& ast);

int countStatements(const Block& b); // every statement, nested ones included
int blockDepth(const Block& b);      // 1 for a flat script

// Builders used by the mutation engine.
Expr makeNum(int v);
Expr makeSense(int senseId);
Expr makeConst(const char* lowerName); // "enemy", "north", ...
Expr makeVar(const std::string& name);
Expr makeBin(Op op, Expr a, Expr b);
Expr makeNot(Expr a);
Expr makeCall(Op fn, Expr a);
Stmt makeAct(ActKind k);
Stmt makeAct(ActKind k, Expr arg);

const char* senseName(int id);
int findSense(const std::string& lowerName);                 // -1 if not a sense
bool findConst(const std::string& lowerName, int& valueOut); // false if not a constant

} // namespace gb
