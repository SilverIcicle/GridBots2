#include "vm.hpp"

namespace gb {
namespace {
inline int32_t wrap(int64_t v) { return (int32_t)(uint32_t)(uint64_t)v; }
inline int32_t boolv(bool b) { return b ? 1 : 0; }
} // namespace

void Vm::load(const Program* p, uint64_t seed) {
    prog_ = p;
    pc_ = 0;
    sp_ = 0;
    for (auto& v : vars_) v = 0;
    for (auto& v : mem_) v = 0;
    for (auto& v : sense) v = 0;
    sense[S_SEEN_DIR] = -1;
    sense[S_HIT_DIR] = -1;
    sense[S_TRIPX] = -1;
    sense[S_TRIPY] = -1;
    rng_.reseed(seed);
}

Action Vm::run(int budget, bool& tripped) {
    tripped = false;
    if (!prog_ || prog_->code.empty()) { tripped = true; return Action(); }
    const Instr* const code = prog_->code.data();
    const int n = (int)prog_->code.size();
    int32_t* const stack = stack_;
    int32_t* const vars = vars_;
    int32_t* const mem = mem_;
    int32_t* const s = sense;
    int pc = pc_;
    int sp = sp_;

#define PUSH(v) do { if (sp >= kStack) { sp_ = 0; pc_ = 0; tripped = true; return Action(); } stack[sp++] = (v); } while (0)
#define POP() (sp > 0 ? stack[--sp] : 0)

    for (int steps = 0; steps < budget; ++steps) {
        if (pc >= n) pc = 0; // falling off the end restarts the script
        const Instr in = code[pc++];
        switch (in.op) {
            case Op::Push: PUSH(in.a); break;
            case Op::LoadVar: PUSH(vars[in.a]); break;
            case Op::StoreVar: vars[in.a] = POP(); break;
            case Op::LoadMem: {
                const uint32_t idx = (uint32_t)POP() & (uint32_t)(kMemSize - 1);
                PUSH(mem[idx]);
                break;
            }
            case Op::StoreMem: {
                const int32_t v = POP();
                const uint32_t idx = (uint32_t)POP() & (uint32_t)(kMemSize - 1);
                mem[idx] = v;
                break;
            }
            case Op::LoadSense: PUSH(s[in.a]); break;
            case Op::Add: { int64_t b = POP(), a = POP(); PUSH(wrap(a + b)); break; }
            case Op::Sub: { int64_t b = POP(), a = POP(); PUSH(wrap(a - b)); break; }
            case Op::Mul: { int64_t b = POP(), a = POP(); PUSH(wrap(a * b)); break; }
            case Op::Div: { int64_t b = POP(), a = POP(); PUSH(b == 0 ? 0 : wrap(a / b)); break; }
            case Op::Mod: { int64_t b = POP(), a = POP(); PUSH(b == 0 ? 0 : wrap(a % b)); break; }
            case Op::Eq: { int32_t b = POP(), a = POP(); PUSH(boolv(a == b)); break; }
            case Op::Ne: { int32_t b = POP(), a = POP(); PUSH(boolv(a != b)); break; }
            case Op::Lt: { int32_t b = POP(), a = POP(); PUSH(boolv(a < b)); break; }
            case Op::Le: { int32_t b = POP(), a = POP(); PUSH(boolv(a <= b)); break; }
            case Op::Gt: { int32_t b = POP(), a = POP(); PUSH(boolv(a > b)); break; }
            case Op::Ge: { int32_t b = POP(), a = POP(); PUSH(boolv(a >= b)); break; }
            case Op::And: { int32_t b = POP(), a = POP(); PUSH(boolv(a != 0 && b != 0)); break; }
            case Op::Or: { int32_t b = POP(), a = POP(); PUSH(boolv(a != 0 || b != 0)); break; }
            case Op::Not: { int32_t a = POP(); PUSH(boolv(a == 0)); break; }
            case Op::Neg: { int64_t a = POP(); PUSH(wrap(-a)); break; }
            case Op::Abs: { int64_t a = POP(); PUSH(wrap(a < 0 ? -a : a)); break; }
            case Op::Min: { int32_t b = POP(), a = POP(); PUSH(a < b ? a : b); break; }
            case Op::Max: { int32_t b = POP(), a = POP(); PUSH(a > b ? a : b); break; }
            case Op::Rand: {
                int32_t a = POP();
                PUSH(a <= 0 ? 0 : (int32_t)(rng_.next() % (uint64_t)a));
                break;
            }
            case Op::Dist: {
                int64_t y = POP(), x = POP();
                int64_t dx = x - s[S_X], dy = y - s[S_Y];
                PUSH(wrap((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy)));
                break;
            }
            case Op::Jmp: pc = in.a; break;
            case Op::Jz: { if (POP() == 0) pc = in.a; break; }
            case Op::Act: {
                Action act;
                act.kind = (ActKind)in.a;
                switch (act.kind) {
                    case ActKind::Turn: {
                        int d = s[S_DIR];
                        if (in.b == 0) { d = (int)((uint32_t)POP() & 3u); }
                        else if (in.b == 1) d = (d + 3) & 3;
                        else if (in.b == 2) d = (d + 1) & 3;
                        else d = (d + 2) & 3;
                        act.a = d;
                        break;
                    }
                    case ActKind::ScanAhead:
                    case ActKind::Attack:
                    case ActKind::Build:
                        act.a = POP();
                        break;
                    case ActKind::ScanAt:
                        act.b = POP();
                        act.a = POP();
                        break;
                    default: break;
                }
                pc_ = pc;
                sp_ = sp;
                return act;
            }
        }
    }
#undef PUSH
#undef POP
    pc_ = pc;
    sp_ = sp;
    tripped = true;
    return Action();
}

} // namespace gb
