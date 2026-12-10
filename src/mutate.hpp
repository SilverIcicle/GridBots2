// Tiered mutation of GridBots scripts.
//
//   Micro  (exploit): exactly 1 small edit to a number, comparison, constant,
//                     operator or turn direction. Control flow is untouched.
//   Local  (adjacent): 1-2 statement edits: insert/delete/replace an action,
//                     wrap one in an if-guard, swap neighbours, add a variable.
//   Macro  (explore): 3-5 edits mixing the above with block-level changes:
//                     duplicate blocks, reorder if/elif branches, wrap code in
//                     a while loop, add "scan at" checks, add or unwrap ifs.
//
// Every mutant is checked: it must compile, stay within the size limits, and
// print differently from its parent.
#pragma once
#include "ast.hpp"
#include "seed.hpp"

#include <string>
#include <vector>

namespace gb {

// Prune is not a mutation tier: it marks a champion whose dead code was removed.
enum class Tier : uint8_t { Clone, Micro, Local, Macro, Prune };
const char* tierName(Tier t);

struct MutateLimits {
    int maxStatements = 300;
    int maxDepth = 8;
    int attempts = 40; // retries before giving up on a tier
    bool build = false; // offer "build" as a new action (set when build_cost > 0)
    // Build types mutation may write (build_types), in this fixed order whatever order they were
    // listed in: wall mine turret decoy charger tripwire smoke. Empty = auto: follow build_allowed.
    std::vector<std::string> buildTypes;
};

// On success `out` holds the mutant and `summary` lists the edits, e.g.
// "number 200 -> 250; wrap 'attack' in if seen == ENEMY".
bool mutate(const Block& parent, Tier tier, Rng& rng, const MutateLimits& lim, Block& out, std::string& summary,
            Program* outProg = nullptr);

// Every single-step simplification of a script, largest removal first: delete a
// statement or block, unwrap an if/while to one of its bodies, drop an else or an
// elif branch. Each result compiles and prints differently from the input.
// Used by the prune pass, which keeps only the ones that change no battle.
struct Simplification {
    Block ast;
    Program prog;
    std::string what;  // e.g. "delete 'v1 = x'"
    int removed = 0;   // statements removed
};
std::vector<Simplification> simplifications(const Block& b);

} // namespace gb
