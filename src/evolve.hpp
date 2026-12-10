// Phase 2 evolution: elite parent + 3 tiered mutants, hundreds of battles per
// generation, winner becomes the next parent.
//
// A whole run is reproducible from settings.seed: generation g, round r always
// uses the same battle seed and generation g always gets the same mutations,
// no matter how many threads run it or whether the run was stopped and resumed.
#pragma once
#include "ast.hpp"
#include "mutate.hpp"
#include "score.hpp"

#include <array>
#include <map>
#include <string>
#include <vector>

namespace gb {

struct Genome {
    int id = 0;
    int parent = -1;     // -1 for ancestors
    int born = 0;        // generation it was created in
    Tier origin = Tier::Clone;
    std::string edits;   // mutation summary relative to the parent ("ancestor" for starting scripts)
    std::string source;  // canonical printed script
    Block ast;
    Program prog;
};

// Parses, compiles and canonicalises a script into a genome.
bool makeGenome(const std::string& source, Genome& g, std::string& err);

// A past champion kept for the history check and the gauntlet's past seats.
struct ArchiveEntry {
    Genome g;
    int gen = 0;  // generation it was archived in
};

// Champion against one archived champion: points per round of the champion in a battle
// with three copies of the old one, minus the old one's own points in the same spot.
// Negative means the old champion is better on its home turf.
struct HistoryEntry {
    int id = 0, gen = 0;
    double lead = 0, se = 0;
};

struct SlotResult {
    double points = 0;  // total over all rounds
    double avgPlace = 0;
    int wins = 0;  // outright first places (a shared first place is not a win)
    int kills = 0, damage = 0, refuels = 0, strikes = 0;
    double outPoints = 0;  // total over the outsider (gauntlet) rounds
    // children: fitness lead per round over the parent (family and gauntlet rounds
    // combined by outsider_weight), and its standard error
    double lead = 0, leadSE = 0;
};

struct GenerationResult {
    int gen = 0;
    std::array<SlotResult, 4> slots;
    int winner = 0;        // slot index; 0 means the parent held on
    bool changed = false;  // a child took over
    double avgTicks = 0;
    double bench = -1;     // champion points/round vs the sample bots; check hasBench
    bool hasBench = false;
    int outsiderRounds = 0; // gauntlet rounds played this generation

    // Confirmation of a takeover on fresh battles. confirmSlot is -1 when no child
    // qualified; otherwise the child that was confirmed, or the best one that failed.
    int confirmSlot = -1;
    bool confirmed = false;
    double confirmLead = 0, confirmSE = 0;
    int failedConfirm = 0;  // qualifying children rejected by confirmation

    // Prune pass. pruned = statements removed (0 = nothing removed or no pass).
    bool pruneRan = false;
    int pruned = 0;
    int prunedFrom = -1;   // id of the champion before pruning

    // Neutral filter.
    int neutralRemutated = 0; // children re-mutated because they behaved exactly like the champion
    int neutralBarred = 0;    // children still identical after every retry (could not take over)

    double holdout = -1;      // champion points/round vs the holdout bots; check hasHoldout
    bool hasHoldout = false;
    std::vector<HistoryEntry> history; // empty when the history check did not run
    bool archived = false;    // the champion was added to the archive this generation
    bool newBest = false;     // the champion set a new best held-out score (saved as best.gb)
};

class Evolver {
public:
    explicit Evolver(const EvolveSettings& s);

    // New run from 1 to 4 starting scripts. Extra scripts fight in generation 0
    // in place of mutants; after that every generation is parent + 3 mutants.
    bool start(const std::vector<std::string>& ancestorSources, std::string& err);
    // Continue a saved run.
    // prunedId: champion id the last prune pass ran on (state.txt pruned_id), -1 if none.
    void resume(int nextGeneration, int nextId, const Genome& champion, int prunedId = -1);
    // Change scoring/rules for the generations that follow (seed stays the run's own).
    void setSettings(const EvolveSettings& s);
    // Empty when the outsider bots loaded; otherwise why gauntlet rounds are off.
    const std::string& outsiderError() const { return outsiderErr_; }
    const std::string& holdoutError() const { return holdoutErr_; }
    // Past champions, oldest first.
    const std::vector<ArchiveEntry>& archive() const { return archive_; }
    // Replaces the archive (used when resuming); sorts by generation and thins to archive_size.
    void setArchive(std::vector<ArchiveEntry> a);
    // The champion with the highest held-out score so far (!hasBest() when none yet).
    // Kept only for the record: it never takes part in selection.
    const Genome& best() const { return best_; }
    bool hasBest() const { return hasBest_; }
    double bestHoldout() const { return bestHoldout_; }
    int bestGen() const { return bestGen_; }
    void setBest(const Genome& g, double holdout, int gen);
    int prunedId() const { return prunedId_; }

    GenerationResult step();

    const Genome& champion() const { return champion_; }
    const std::array<Genome, 4>& contestants() const { return slots_; } // the generation just played
    int nextGeneration() const { return gen_; }
    int nextId() const { return nextId_; }
    const EvolveSettings& settings() const { return s_; }

    // Average points per round for `g` against hunter, scavenger and camper on
    // a fixed set of seeds, so values are comparable across generations.
    double benchmark(const Genome& g) const;
    // Average points per round for `g` against the holdout bots on fixed seeds.
    double holdoutScore(const Genome& g) const;
    // JSON replay of one round of the generation just played.
    std::string replayJson(int round) const;
    // Label used in replays and logs, e.g. "elite#12" or "macro#40".
    std::string label(int slot) const;

private:
    void breed(GenerationResult& res);
    void loadOutsiders();
    void thinArchive();
    void historyCheck(GenerationResult& res) const;
    bool outsidersOn() const { return outsiderErr_.empty() && s_.outsiderRounds > 0 && s_.outsiderWeight > 0; }
    void prune(GenerationResult& res);

    EvolveSettings s_;
    Genome champion_;
    std::array<Genome, 4> slots_;
    std::vector<Genome> pendingAncestors_;
    int gen_ = 0;
    int nextId_ = 1;
    int lastGen_ = -1;
    int prunedId_ = -1;
    std::vector<Program> outsiders_; // three opponents for gauntlet rounds
    std::string outsiderErr_;
    std::vector<Program> holdout_;   // three opponents for the held-out check
    std::string holdoutErr_;
    std::array<bool, 4> neutral_{};  // slot behaved exactly like the champion: cannot take over
    std::vector<ArchiveEntry> archive_;
    Genome best_;
    bool hasBest_ = false;
    double bestHoldout_ = -1;
    int bestGen_ = -1;
    mutable std::map<int, std::vector<double>> histBase_; // cached {o,o,o,o} scores per archive id
    mutable std::string histBaseKey_;
};

// Called at the start of every worker thread evolution creates (the GUI uses it to
// lower their priority so the desktop stays responsive). Set before running.
void setWorkerThreadHook(void (*fn)());

// Source of a sample bot by name (hunter, scavenger, camper, wanderer), or nullptr.
const char* builtinBot(const std::string& name);

// Folders searched for outsider and holdout bots given by name: "builder" finds
// <dir>/builder.gb. A path or file name that exists as given always wins.
void addBotSearchDir(const std::string& dir);
// Checks an outsider/holdout list ("hunter, builder, C:\\bots\\x.gb"): "" when every bot
// loads and compiles, else the reason. `what` names the setting in the message.
std::string checkBotList(const std::string& what, const std::string& list);

// Battle seed for round `round` of generation `gen`, and which slot each robot
// index holds (robot i = slot order[i]). Lets a GUI rebuild a scored battle exactly.
uint64_t roundSetup(const EvolveSettings& s, int gen, int round, int order[4]);

// ---- run directory: settings.cfg, state.txt, champion.gb, log.csv,
//      lineage.csv, champions/, replays/ ----
bool runCreate(const std::string& dir, const EvolveSettings& s, std::string& err);
bool runLoad(const std::string& dir, EvolveSettings& s, int& nextGen, int& nextId, Genome& champion,
             std::string& err, int* prunedId = nullptr);
void runRecord(const std::string& dir, const Evolver& ev, const GenerationResult& r);
// Loads archive/ into the evolver. A run from before the archive existed gets one built
// from champions/ (the champion at every archive_every generations) and written out.
// Lineage details (parent, tier, edits) come from lineage.csv, and the archive files are
// rewritten so their headers carry them.
void runLoadArchive(const std::string& dir, Evolver& ev);
// Loads the best champion (best_id in state.txt, source from champions/) into the evolver
// and rewrites best.gb if it is missing or stale. A run without best_id gets its best
// rebuilt from the highest holdout_ppr in checks.csv.
void runLoadBest(const std::string& dir, Evolver& ev);
// Changes a stopped run's settings from generation `gen` on: rewrites settings.cfg and
// adds the new settings to settings_history.txt.
void runChangeSettings(const std::string& dir, int gen, const EvolveSettings& s);

} // namespace gb
