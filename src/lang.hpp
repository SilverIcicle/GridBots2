// GridBots script language: compiler to a flat bytecode program.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace gb {

constexpr int kMaxVars = 32;   // distinct user variables per script
constexpr int kMemSize = 64;   // size of the mem[] array
constexpr int kMaxCode = 2000; // max bytecode instructions per script

// Read-only values a script can see (refreshed by the arena before each run).
enum Sense {
    S_X, S_Y, S_DIR, S_ENERGY,
    S_SEEN, S_SEEN_DIR,        // result of the last scan
    S_ACT_OK,                      // did the last action succeed (move happened, attack landed, ...)
    S_ATTACKED, S_HIT_DIR,     // took damage last tick / direction the attacker is in
    S_TICK, S_ALIVE,
    S_WIDTH, S_HEIGHT, S_MAXENERGY,
    S_TRIPX, S_TRIPY,          // tile where an enemy crossed one of your tripwires last tick, or -1
    S_CLONE,                   // 1 in a decoy clone, 0 in a player
    S_ISSHIELDED,              // 1 while this robot's shield is active, 0 otherwise
    S_COUNT
};

enum class Op : uint8_t {
    Push, LoadVar, StoreVar, LoadMem, StoreMem, LoadSense,
    Add, Sub, Mul, Div, Mod,
    Eq, Ne, Lt, Le, Gt, Ge, And, Or, Not, Neg,
    Abs, Min, Max, Rand, Dist,
    Jmp, Jz, Act
};

// Things a robot can do on its turn. Each costs exactly one tick.
// Build is last so older replays and saved action numbers keep their meaning.
enum class ActKind : uint8_t { Idle, Move, Turn, ScanAhead, ScanAt, Attack, Defend, Refuel, Build };

struct Instr {
    Op op;
    uint8_t b;
    uint16_t line;
    int32_t a;
};

struct Program {
    std::vector<Instr> code;
    std::vector<std::string> varNames;
};

struct CompileError {
    int line = 0;
    std::string message;
};

// Returns true on success. On failure fills `err` (line is 1-based).
bool compile(const std::string& source, Program& out, CompileError& err);

} // namespace gb
