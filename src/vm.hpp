// Resumable virtual machine that runs one robot's script.
#pragma once
#include "lang.hpp"
#include "seed.hpp"

namespace gb {

struct Action {
    ActKind kind = ActKind::Idle;
    int a = 0; // Turn: new absolute direction. ScanAhead/Attack: distance. ScanAt: x. Build: what (WALL).
    int b = 0; // ScanAt: y.
};

class Vm {
public:
    void load(const Program* p, uint64_t seed);

    // Runs until the script performs an action or `budget` instructions have
    // executed (the "monitor"). If the budget runs out, `tripped` is set and
    // the robot idles this tick; the script resumes where it stopped next tick.
    Action run(int budget, bool& tripped);

    int32_t sense[S_COUNT] = {};

    // Exposed for debugging/tests.
    int32_t var(int i) const { return vars_[i]; }
    int32_t mem(int i) const { return mem_[i]; }

private:
    const Program* prog_ = nullptr;
    int pc_ = 0;
    int32_t vars_[kMaxVars] = {};
    int32_t mem_[kMemSize] = {};
    static constexpr int kStack = 256;
    int32_t stack_[kStack] = {};
    int sp_ = 0;
    Rng rng_;
};

} // namespace gb
