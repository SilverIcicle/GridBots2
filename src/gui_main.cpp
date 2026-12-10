// GridBots Win32 GUI: Battle, Evolve, Code and Scoring tabs.
// Styled to match viewer/replay.html. Shapes use GDI+ (anti-aliased), text GDI.
//
// Evolution runs on a worker thread. After each generation it publishes a
// snapshot under a mutex and posts WM_APP_EVO; the UI thread only reads the
// snapshot. The Evolver itself is touched by the UI only while the worker is
// stopped. While the Evolve tab is open, the arena plays real battles from the
// latest generation (the "showcase") so there is always something to watch.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <objidl.h>
#include <shellapi.h>

#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

#include "arena.hpp"
#include "evolve.hpp"
#include "replay.hpp"
#include "score.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shell32.lib")

using namespace gb;
namespace gp = Gdiplus;
namespace fs = std::filesystem;

namespace {

// ---------------------------------------------------------------- palette
constexpr uint32_t P_BG = 0x14161a;
constexpr uint32_t P_ARENA = 0x0d0f12;
constexpr uint32_t P_GRID = 0x1b1f26;
constexpr uint32_t P_CARD = 0x1c2026;
constexpr uint32_t P_BTN = 0x2a2f38;
constexpr uint32_t P_BTN_HOVER = 0x333a45;
constexpr uint32_t P_BTN_HI = 0x3a414d;
constexpr uint32_t P_TEXT = 0xe6e8ec;
constexpr uint32_t P_MUTED = 0x9aa3b0;
constexpr uint32_t P_BATTERY = 0xf5c542;
constexpr uint32_t P_BLOCKED = 0x77ffdd;
constexpr uint32_t P_GO = 0x2f6b4a;  // auto-run / dirty-apply highlight
constexpr uint32_t P_HOLDOUT = 0x4ee08a; // held-out score line on Evolve chart
constexpr uint32_t P_COMMENT = 0x6f8275; // # comments in Code tab
constexpr uint32_t P_SENSE = 0x7cc7ff;   // read-only senses in Code tab
constexpr uint32_t P_BOT[4] = {0xff5d5d, 0x4ee08a, 0x5aa2ff, 0xd98bff};
constexpr uint32_t P_WALL = 0x16244a, P_WALL_EDGE = 0x3b6fd6; // maze walls, same as viewer/replay.html
constexpr uint32_t P_BUILT_EDGE = 0xd9a066;                    // built walls (fill shades with wear), same as the viewer

inline COLORREF cr(uint32_t c) { return RGB((c >> 16) & 255, (c >> 8) & 255, c & 255); }
inline gp::Color gc(uint32_t c, BYTE a = 255) {
    return gp::Color(a, (BYTE)((c >> 16) & 255), (BYTE)((c >> 8) & 255), (BYTE)(c & 255));
}
uint32_t fade(uint32_t fg, uint32_t bg, float t) {
    auto ch = [&](int s) {
        float f = (float)((fg >> s) & 255), b = (float)((bg >> s) & 255);
        return (uint32_t)(b + (f - b) * t + 0.5f) << s;
    };
    return ch(16) | ch(8) | ch(0);
}

// ---------------------------------------------------------------- layout
constexpr UINT_PTR kBattleTimer = 1, kShowTimer = 2, kPanelTimer = 3;
constexpr UINT WM_APP_EVO = WM_APP + 1;
constexpr UINT WM_APP_EVO_DONE = WM_APP + 2;
constexpr int kGridX = 16, kGridY = 16, kCell = 17, kGridPx = 40 * kCell;
constexpr int kPanelX = kGridX + kGridPx + 20;
constexpr int kPanelW = 420;
constexpr int kPanelR = kPanelX + kPanelW;
constexpr int kClientW = kPanelR + 20;
constexpr int kClientH = kGridY * 2 + kGridPx;
constexpr int kTabsY = 12, kTabH = 28;
constexpr int kRowH = 28;
// battle tab
constexpr int kBRowButtons = 84, kBRowSeed = 122, kBRowSpeed = 158, kCardsY = 198, kCardH = 100, kCardGap = 8;
constexpr int kLoadW = 62, kPickW = 22, kLoadH = 24;
constexpr int kScrubY = 628, kScrubH = 14;
constexpr int kSpeedX = kPanelX + 50, kSpeedW = 64, kSpeedGap = 4;
// evolve tab
constexpr int kERow1 = 84, kERow2 = 122, kERow3 = 196; // the speed row (kBRowSpeed) is shared with Battle
constexpr int kStatsY = 236, kStatsH = 104, kChartY = 348, kChartH = 150, kEventsY = 506, kEventsH = 104,
              kShowY = 618;
// code tab
constexpr int kCodeHeadY = 120, kCodeY = 200, kCodeLineH = 16, kCodeGutter = 44;
// scoring tab
constexpr int kSSubY = 74, kSSubH = 24;
constexpr int kSRow0 = 104, kSStep = 25, kSRowH = 21;
constexpr int kSBuildY = 608; // "Builds" dropdown row (always visible on Scoring tab)
constexpr int kSButtonsY = 642; // buttons, status and one hint line end at 708, inside 712 px client height

enum Tab { TAB_BATTLE, TAB_EVOLVE, TAB_CODE, TAB_SCORING };
constexpr int kTabCount = 4;
// The showcase battle plays in the arena on these tabs.
inline bool showcaseTab(int t) { return t == TAB_EVOLVE || t == TAB_CODE; }

enum ControlId {
    ID_TAB_0 = 100, ID_TAB_LAST = ID_TAB_0 + kTabCount - 1,
    ID_BTN_PLAY = 110, ID_BTN_STEP_BACK, ID_BTN_STEP, ID_BTN_RESET, ID_BTN_MATCH100, ID_BTN_REPLAY,
    ID_EDIT_SEED, ID_BTN_RANDOM, ID_BTN_MAP,
    ID_BTN_LOAD_0 = 200, ID_BTN_LOAD_3 = 203,
    ID_BTN_PICK_0 = 210, ID_BTN_PICK_3 = 213,
    ID_BTN_SPEED_0 = 300, ID_BTN_SPEED_4 = 304,
    ID_EV_NEW = 400, ID_EV_RESUME, ID_EV_FROM, ID_EV_SEED, ID_EV_RANDOM, ID_EV_THREADS, ID_EV_FOLDER,
    ID_EV_AUTO, ID_EV_STEP, ID_EV_WATCH, ID_EV_CHAMP, ID_EV_BEST, ID_EV_SHOW_PAUSE,
    ID_SC_APPLY = 500, ID_SC_DEFAULTS, ID_SC_LOAD, ID_SC_SAVE,
    ID_SC_OUTSIDER_BROWSE = 510, ID_SC_HOLDOUT_BROWSE = 511,
    ID_SC_SUB_0 = 520, ID_SC_SUB_2 = 522, ID_SC_PRESETS = 525,
    ID_SC_FIELD_0 = 600,
    ID_SC_BUILDS = 680, // allowed-builds dropdown
    ID_CODE_OLDER = 700, ID_CODE_NEWER, ID_CODE_LATEST, ID_CODE_COPY, ID_CODE_SAVE, ID_CODE_SOURCE,
    ID_MENU_SLOT1 = 900, ID_MENU_ALL4, ID_MENU_FILE, ID_MENU_PROTECTIVE,
    ID_MENU_PRESET_0 = 920,
    ID_MENU_CODE_SRC_0 = 940,
    ID_MENU_BUILD_ALL = 960, ID_MENU_BUILD_NONE = 961, ID_MENU_BUILD_0 = 962,
    ID_MENU_PICK_BASE = 1000
};

const char* kSpeedNames[5] = {"Slow", "Normal", "Fast", "5x", "25x"};
const char* kActNames[9] = {"wait", "move", "turn", "scan", "scan", "attack", "defend", "refuel", "build"};
const char* kDirNames[4] = {"N", "E", "S", "W"};

const char* kDefaultNames[4] = {"hunter", "scavenger", "turret", "wanderer"};
const char* kDefaultScripts[4] = {
    "if attacked then defend\n"
    "scan ahead 1\n"
    "if seen == ENEMY then attack\n"
    "if seen == BATTERY\n"
    "  move\n"
    "  refuel\n"
    "elif seen == WALL\n"
    "  turn right\n"
    "else\n"
    "  if rand(8) == 0 then turn rand(4)\n"
    "  move\n"
    "end\n",

    "if attacked then defend\n"
    "scan ahead 1\n"
    "if seen == BATTERY\n"
    "  move\n"
    "  refuel\n"
    "elif seen == ENEMY\n"
    "  if energy > 250 then attack\n"
    "  turn back\n"
    "  move\n"
    "elif seen == WALL\n"
    "  turn left\n"
    "else\n"
    "  move\n"
    "end\n",

    "if attacked\n"
    "  turn hit_dir\n"
    "  attack\n"
    "end\n"
    "scan ahead 1\n"
    "if seen == ENEMY then attack\n"
    "turn right\n",

    "scan ahead 1\n"
    "if seen == ENEMY then attack\n"
    "if seen == BATTERY\n"
    "  move\n"
    "  refuel\n"
    "end\n"
    "if rand(4) == 0 then turn rand(4)\n"
    "move\n"};

// Editable settings on the Scoring tab, split across 3 sub-tabs so every engine setting is reachable.
struct Field {
    const char* label;
    const char* key;
    int col;    // 0 left, 1 right, 2 wide
    int row;
    int subTab; // 0 = Points & Evo, 1 = Safeguards, 2 = Arena & Builds
    HWND edit = nullptr;
};
Field kFields[] = {
    // Sub-tab 0: Points & Evolution
    {"Placement 1st-4th", "w_place", 2, 1, 0},
    {"Per kill", "w_kill", 0, 2, 0},           {"Per damage point", "w_damage", 1, 2, 0},
    {"Per refuel", "w_refuel", 0, 3, 0},       {"Refuel cap", "refuel_cap", 1, 3, 0},
    {"Per tick alive", "w_survival", 0, 4, 0}, {"Per strike", "w_strike", 1, 4, 0},
    {"Strike cap", "strike_cap", 0, 5, 0},
    {"Rounds / gen", "rounds", 0, 7, 0},       {"Confidence (SE)", "confidence", 1, 7, 0},
    {"Margin (pts)", "margin", 0, 8, 0},       {"Bench every", "bench_every", 1, 8, 0},
    {"Bench rounds", "bench_rounds", 0, 9, 0}, {"Replay every", "replay_every", 1, 9, 0},
    {"Outsider bot(s)", "outsider", 2, 10, 0},
    {"Outsider rounds", "outsider_rounds", 0, 11, 0}, {"Outsider weight", "outsider_weight", 1, 11, 0},
    {"Confirm rounds", "confirm_rounds", 0, 12, 0},   {"Confirm (SE)", "confirm_confidence", 1, 12, 0},
    {"Prune every", "prune_every", 0, 13, 0},         {"Prune rounds", "prune_rounds", 1, 13, 0},
    // Sub-tab 1: Safeguards, Holdout, Archive & Mutation Limits
    {"Holdout bot(s)", "holdout", 2, 1, 1},
    {"Holdout every", "holdout_every", 0, 2, 1},     {"Holdout rounds", "holdout_rounds", 1, 2, 1},
    {"Past champ seats", "outsider_past", 0, 3, 1},
    {"Neutral rounds", "neutral_rounds", 0, 5, 1},   {"Neutral retries", "neutral_retries", 1, 5, 1},
    {"Archive every", "archive_every", 0, 6, 1},     {"Archive size", "archive_size", 1, 6, 1},
    {"History every", "history_every", 0, 7, 1},     {"History rounds", "history_rounds", 1, 7, 1},
    {"Max statements", "max_statements", 0, 9, 1},   {"Max block depth", "max_depth", 1, 9, 1},
    // Sub-tab 2: Arena Rules & Building Limits
    {"Attack damage", "attack_damage", 0, 1, 2},     {"Attack range", "attack_range", 1, 1, 2},
    {"Scan range", "scan_range", 0, 2, 2},           {"Script budget", "budget", 1, 2, 2},
    {"Batteries", "batteries", 0, 3, 2},             {"Start energy", "start_energy", 1, 3, 2},
    {"Max energy", "max_energy", 0, 4, 2},           {"Map (open/maze)", "map", 1, 4, 2},
    {"Wall density %", "wall_density", 0, 5, 2},     {"Map seed", "map_seed", 1, 5, 2},
    {"Build cost", "build_cost", 0, 7, 2},           {"Max walls", "build_max", 1, 7, 2},
    {"Wall hits", "wall_hits", 0, 8, 2},             {"Max mines", "mine_max", 1, 8, 2},
    {"Max decoys", "decoy_max", 0, 9, 2},            {"Decoy energy", "decoy_energy", 1, 9, 2},
    {"Chargers / match", "charger_total", 0, 10, 2}, {"Charge amount", "charge_amount", 1, 10, 2},
    {"Charge rate", "charge_rate", 0, 11, 2},        {"Charge range", "charge_range", 1, 11, 2},
    {"Max tripwires", "trip_max", 0, 12, 2},         {"Max smoke", "smoke_max", 1, 12, 2},
    {"Smoke ticks", "smoke_ticks", 0, 13, 2},        {"Portals / match", "portal_max", 1, 13, 2},
    {"Portal range", "portal_range", 0, 14, 2},      {"Shockwaves", "shockwave_max", 1, 14, 2},
    {"Shock range", "shockwave_range", 0, 15, 2},    {"Max snares", "snare_max", 1, 15, 2},
    {"Snare ticks", "snare_ticks", 0, 16, 2},        {"Max bombs", "bomb_max", 1, 16, 2},
    {"Bomb fuse", "bomb_fuse", 0, 17, 2},            {"Bomb range", "bomb_range", 1, 17, 2},
    {"Harvesters", "harvester_total", 0, 18, 2},     {"Harvest rate", "harvester_rate", 1, 18, 2},
    {"Shield ticks", "shield_ticks", 0, 19, 2},
};
constexpr int kFieldCount = (int)(sizeof(kFields) / sizeof(kFields[0]));
const struct { const char* title; int row; int subTab; } kSections[] = {
    {"Battle points", 0, 0}, {"Evolution & selection", 6, 0},
    {"Held-out & past champions", 0, 1}, {"Neutral filter & archive", 4, 1}, {"Mutation limits", 8, 1},
    {"Arena rules & map", 0, 2}, {"Building limits", 6, 2}};

RECT fieldEditRect(const Field& f) {
    const int y = kSRow0 + f.row * kSStep;
    if (f.col == 2) return {kPanelX + 132, y, kPanelX + 132 + 196, y + kSRowH};
    const int x = f.col == 0 ? kPanelX + 132 : kPanelX + 132 + 212;
    return {x, y, x + 76, y + kSRowH};
}
RECT fieldLabelRect(const Field& f) {
    const int y = kSRow0 + f.row * kSStep;
    const int x = f.col == 1 ? kPanelX + 220 : kPanelX;
    return {x, y, x + 124, y + kSRowH};
}
int sectionY(int row) { return kSRow0 + row * kSStep + 3; }

// ---------------------------------------------------------------- state
struct BotSlot {
    std::string name, path, source;
    Program prog;
};

struct Ctl {
    HWND h;
    int tab;    // -1 = always visible, -2 = Battle and Evolve tabs
    int subTab; // for TAB_SCORING: -1 = always on Scoring, 0..2 = specific sub-tab
};

struct EditBox {
    RECT rc;
    int tab;
    int subTab;
};

struct AppState {
    HWND hwnd = nullptr;
    float dpiScale = 1.0f;
    int tab = TAB_BATTLE;
    int scoringSubTab = 0; // 0 = Points & Evo, 1 = Safeguards, 2 = Arena & Builds
    bool scoringDirty = false;
    bool loadingFields = false;
    HWND hoverBtn = nullptr;
    std::vector<Ctl> ctls;
    std::vector<EditBox> boxes; // rounded edit backdrops per tab/sub-tab

    // battle
    HWND btnPlay = nullptr, editSeed = nullptr, btnMap = nullptr;
    HWND speedBtns[5] = {};
    uint64_t seed = 1;
    BotSlot slots[4];
    std::unique_ptr<Arena> arena;
    std::unique_ptr<Replay> replay;
    std::vector<Arena> battleKeyframes; // keyframe every 32 ticks for instant step-back & scrubbing
    int battleMaxTick = 0;
    bool scrubbing = false;
    bool running = false;
    int speedIdx = 1, timerMs = 40, ticksPerFrame = 1;
    int hoverTx = -1, hoverTy = -1; // tile hovered by mouse on arena

    // settings used by battles and new runs
    EvolveSettings settings;
    std::string scoringStatus = "Edit values and press Apply.";
    // Evolve tab: true while painting a showcase frame, when only the arena and the showcase strip
    // under the panel are invalid (the chart, stats and events are left as they are in the back buffer).
    bool panelStripOnly = false;
    int allowedEdit = 0x1fff; // the Scoring tab's build toggles (applied with the other fields)
    EvolveSettings scoringBase;

    // evolve tab
    HWND evSeed = nullptr, evThreads = nullptr, evAuto = nullptr, evFrom = nullptr;
    HWND evNew = nullptr, evResume = nullptr, evRandom = nullptr, evStep = nullptr;
    HWND evShowPause = nullptr;
    int startMode = 0; // 0 = battle slot 1, 1 = all four battle bots, 2 = file
    std::string startFile, startFileSource;
    std::string exeDir;
    bool showcasePaused = false;
    int eventsScroll = 0; // 0 = pinned to newest events; >0 = scrolled back

    // code tab
    int codeSource = 0;  // 0 = evo champions, 1 = best.gb, 2..5 = battle slot 0..3
    int codeIndex = -1;  // champion history index being viewed; -1 = follow the latest
    int codeScroll = 0;  // first visible line
    bool codeDragging = false;
    int runEpoch = 0;    // increments on new/resumed run to invalidate diff cache
    int diffEpoch = -1, diffId = -2, diffPrev = -2;
    std::vector<char> diffAdded;
    int diffA = 0, diffR = 0;
    uint64_t battleArenaTag = 0, showArenaTag = 0;

    HFONT fontUi = nullptr, fontBold = nullptr, fontSmall = nullptr, fontMono = nullptr;
    HBRUSH brushBtn = nullptr;

    // persistent double-buffer backbuffer (avoids reallocating ~3.3 MB HBITMAP every frame)
    HDC memDC = nullptr;
    HBITMAP memBmp = nullptr;
    HGDIOBJ memOld = nullptr;
    int memW = 0, memH = 0;
} g;

inline int sc(int px) { return (int)(px * g.dpiScale + (px >= 0 ? 0.5f : -0.5f)); }
inline int unsc(int px) { return (int)(px / g.dpiScale + (px >= 0 ? 0.5f : -0.5f)); }

// Pre-tokenized code line for fast Code tab painting without per-frame string allocations.
struct CodeRun { std::string text; uint32_t col; };
struct CodeTokenCache {
    int epoch = -1, id = -2;
    std::string sourceKey;
    std::vector<std::vector<CodeRun>> lines;
} gTokCache;

// ---- evolution worker and its published snapshot ----
struct HistPt { int gen; double champPpr; double bench; bool hasBench = false; };

// One entry per champion, in the order they took over (matches the champions/ folder).
struct ChampEntry {
    int gen = 0, id = 0, parent = -1;
    std::string tier;   // micro/local/macro/ancestor
    std::string edits;
    std::string source;
};

struct Evo {
    std::unique_ptr<Evolver> ev;  // UI may touch only while !running
    std::string dir;
    EvolveSettings settings;      // the run's own settings
    std::thread th;
    std::atomic<bool> running{false};
    std::atomic<bool> stopReq{false};
    std::atomic<bool> posted{false};
    std::atomic<bool> dirty{false};

    std::mutex mx; // guards everything below
    int nextGen = 0;
    Genome champ;
    bool hasChamp = false;
    std::array<Genome, 4> contestants;
    std::array<std::string, 4> labels;
    int contestGen = -1;
    std::vector<HistPt> hist;
    std::vector<std::pair<int, double>> benchPts;   // compact benchmark series for O(1)-copy chart
    std::vector<std::pair<int, double>> holdoutPts; // compact held-out series
    bool hasBest = false;
    int bestId = -1, bestGen = -1;
    double bestHoldout = 0;
    Genome bestGenome;
    std::deque<std::string> events;
    int takeovers = 0, tierWins[4] = {0, 0, 0, 0};
    double lastBench = 0;
    bool hasLastBench = false;
    int lastBenchGen = -1;
    double lastOutsider = 0; // champion points/round in the outsider rounds of the last generation
    bool hasLastOutsider = false;
    int rejected = 0;         // takeovers stopped by confirmation
    int prunes = 0;
    int identical = 0;        // children re-mutated or barred because they behaved like the champion
    double gps = 0;
    std::vector<ChampEntry> champHist;
} E;

// ---- showcase battle shown in the arena on the Evolve tab ----
struct Showcase {
    std::array<Program, 4> progs;
    std::array<std::string, 4> names;
    std::unique_ptr<Arena> arena;
    int gen = -1, round = 0, holdFrames = 0;
} S;

// ---------------------------------------------------------------- helpers
std::string fileStem(const std::string& path) {
    size_t s = path.find_last_of("/\\");
    std::string n = (s == std::string::npos) ? path : path.substr(s + 1);
    size_t d = n.find_last_of('.');
    return (d == std::string::npos || d == 0) ? n : n.substr(0, d);
}

std::string getText(HWND h) {
    const int len = GetWindowTextLengthA(h);
    if (len <= 0) return {};
    std::string out((size_t)len + 1, '\0');
    const int got = GetWindowTextA(h, &out[0], len + 1);
    out.resize((size_t)std::max(0, got));
    return out;
}

uint64_t makeRandomSeed() {
    std::random_device rd;
    std::uniform_int_distribution<uint64_t> dist(1, 999999999ULL);
    std::mt19937_64 gen(((uint64_t)rd() << 32) ^ rd());
    return dist(gen);
}

std::string fmtNum(double d, int prec = 2) {
    char b[32];
    std::snprintf(b, sizeof b, "%.*f", prec, d);
    return b;
}

std::map<std::string, std::string> settingsMap(const EvolveSettings& s) {
    std::map<std::string, std::string> m;
    std::istringstream in(settingsText(s));
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        auto trim = [](std::string x) {
            size_t a = x.find_first_not_of(' '), b = x.find_last_not_of(' ');
            return a == std::string::npos ? std::string() : x.substr(a, b - a + 1);
        };
        m[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    // settings.cfg leaves newer build settings out when those builds are off (to keep old runs' fingerprints);
    // the Scoring tab still needs a value in their fields.
    m.emplace("portal_max", std::to_string(s.rules.portalMax));
    m.emplace("portal_range", std::to_string(s.rules.portalRange));
    m.emplace("shockwave_max", std::to_string(s.rules.shockwaveMax));
    m.emplace("shockwave_range", std::to_string(s.rules.shockwaveRange));
    m.emplace("snare_max", std::to_string(s.rules.snareMax));
    m.emplace("snare_ticks", std::to_string(s.rules.snareTicks));
    m.emplace("bomb_max", std::to_string(s.rules.bombMax));
    m.emplace("bomb_fuse", std::to_string(s.rules.bombFuse));
    m.emplace("bomb_range", std::to_string(s.rules.bombRange));
    m.emplace("harvester_total", std::to_string(s.rules.harvesterTotal));
    m.emplace("harvester_rate", std::to_string(s.rules.harvesterRate));
    m.emplace("shield_ticks", std::to_string(s.rules.shieldTicks));
    return m;
}

RECT cardRect(int i) {
    int y = kCardsY + i * (kCardH + kCardGap);
    return {kPanelX, y, kPanelR, y + kCardH};
}

void fillRound(gp::Graphics& gr, uint32_t col, float x, float y, float w, float h, float r, BYTE alpha = 255) {
    gp::SolidBrush br(gc(col, alpha));
    float d = std::min(r * 2, std::min(w, h));
    if (d < 1.0f) { gr.FillRectangle(&br, x, y, w, h); return; }
    gp::GraphicsPath p;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
    gr.FillPath(&br, &p);
}

void prepGraphics(gp::Graphics& gr) {
    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
}

void invalidatePanel() {
    RECT r = {sc(kPanelX - 4), 0, sc(kClientW), sc(kClientH)};
    RedrawWindow(g.hwnd, &r, nullptr, RDW_INVALIDATE | RDW_NOCHILDREN);
}

void invalidateArenaOnly() {
    RECT r = {0, 0, sc(kPanelX - 4), sc(kClientH)};
    RedrawWindow(g.hwnd, &r, nullptr, RDW_INVALIDATE | RDW_NOCHILDREN);
}

void invalidateShowcaseArea() {
    invalidateArenaOnly();
    if (g.tab == TAB_EVOLVE) {
        RECT r = {sc(kPanelX - 4), sc(kShowY - 2), sc(kClientW), sc(kClientH)};
        RedrawWindow(g.hwnd, &r, nullptr, RDW_INVALIDATE | RDW_NOCHILDREN);
    }
}

void invalidateBattleFooter() {
    RECT r = {sc(kPanelX - 4), sc(kScrubY - 4), sc(kClientW), sc(kClientH)};
    RedrawWindow(g.hwnd, &r, nullptr, RDW_INVALIDATE | RDW_NOCHILDREN);
}

bool copyToClipboard(const std::string& text) {
    if (!OpenClipboard(g.hwnd)) return false;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1);
    if (!hg) { CloseClipboard(); return false; }
    if (void* p = GlobalLock(hg)) {
        std::memcpy(p, text.c_str(), text.size() + 1);
        GlobalUnlock(hg);
    }
    SetClipboardData(CF_TEXT, hg);
    CloseClipboard();
    return true;
}

void updateControlStates() {
    const bool busy = E.running.load();
    auto en = [&](HWND h, bool on) {
        if (!h) return;
        const BOOL want = on ? TRUE : FALSE;
        if (IsWindowEnabled(h) != want) {
            EnableWindow(h, want);
            InvalidateRect(h, nullptr, FALSE);
        }
    };
    en(g.evNew, !busy);
    en(g.evResume, !busy);
    en(g.evFrom, !busy);
    en(g.evSeed, !busy);
    en(g.evRandom, !busy);
    en(g.evThreads, !busy);
    en(g.evStep, !busy);
}

void markScoringDirty(bool dirty) {
    if (g.scoringDirty == dirty) return;
    g.scoringDirty = dirty;
    if (HWND h = GetDlgItem(g.hwnd, ID_SC_APPLY)) InvalidateRect(h, nullptr, FALSE);
}

// ---------------------------------------------------------------- battle tab
constexpr int kKeyframeStride = 32;

void setRunning(bool run) {
    g.running = run;
    if (g.running) SetTimer(g.hwnd, kBattleTimer, (UINT)g.timerMs, nullptr);
    else KillTimer(g.hwnd, kBattleTimer);
    SetWindowTextA(g.btnPlay, g.running ? "Pause" : "Play");
    InvalidateRect(g.btnPlay, nullptr, FALSE);
}

void applySpeed(int idx) {
    g.speedIdx = idx;
    // 5x and 25x repaint 30 times a second with more ticks per frame (same speed, half the drawing).
    static const int ms[5] = {150, 40, 16, 33, 33}, per[5] = {1, 1, 1, 10, 50};
    g.timerMs = ms[idx];
    g.ticksPerFrame = per[idx];
    if (g.running) SetTimer(g.hwnd, kBattleTimer, (UINT)g.timerMs, nullptr);
    if (showcaseTab(g.tab)) SetTimer(g.hwnd, kShowTimer, (UINT)g.timerMs, nullptr);
    for (HWND b : g.speedBtns) InvalidateRect(b, nullptr, FALSE);
}

void resetMatch() {
    setRunning(false);
    std::string s = getText(g.editSeed);
    if (!s.empty()) g.seed = std::strtoull(s.c_str(), nullptr, 10);
    else SetWindowTextA(g.editSeed, std::to_string(g.seed).c_str());
    std::vector<const Program*> progs;
    std::vector<std::string> names;
    for (int i = 0; i < 4; ++i) {
        progs.push_back(&g.slots[i].prog);
        names.push_back(g.slots[i].name);
    }
    g.arena = std::make_unique<Arena>(g.settings.rules, progs, g.seed);
    ++g.battleArenaTag;
    g.battleKeyframes.clear();
    g.battleKeyframes.push_back(*g.arena);
    g.battleMaxTick = 0;
    g.replay = std::make_unique<Replay>(*g.arena, names, g.seed);
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void stepMatch(int steps) {
    if (!g.arena || g.arena->over()) { setRunning(false); return; }
    // If stepped forward from an earlier scrubbed tick, trim future keyframes and rebuild replay from here cleanly.
    const int curTick = g.arena->tickCount();
    if (curTick < g.battleMaxTick) {
        const size_t keepKf = (size_t)(curTick / kKeyframeStride) + 1;
        if (g.battleKeyframes.size() > keepKf)
            g.battleKeyframes.erase(g.battleKeyframes.begin() + (std::ptrdiff_t)keepKf, g.battleKeyframes.end());
        g.battleMaxTick = curTick;
    }
    for (int i = 0; i < steps && !g.arena->over(); ++i) {
        g.arena->tick();
        const int tk = g.arena->tickCount();
        if (tk > g.battleMaxTick) {
            g.battleMaxTick = tk;
            if (g.replay) g.replay->capture(*g.arena);
            if (tk % kKeyframeStride == 0) g.battleKeyframes.push_back(*g.arena);
        }
    }
    if (g.arena->over()) setRunning(false);
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void seekBattle(int targetTick) {
    if (!g.arena || g.battleKeyframes.empty()) return;
    setRunning(false);
    targetTick = std::max(0, std::min(targetTick, g.battleMaxTick));
    if (targetTick == g.arena->tickCount()) return;
    const size_t kfIdx = std::min((size_t)(targetTick / kKeyframeStride), g.battleKeyframes.size() - 1);
    *g.arena = g.battleKeyframes[kfIdx];
    while (g.arena->tickCount() < targetTick && !g.arena->over()) g.arena->tick();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

std::string describeHoverTile(const Arena* view, const std::string names[4]) {
    if (!view || g.hoverTx < 0 || g.hoverTy < 0) return {};
    const int tx = g.hoverTx, ty = g.hoverTy;
    if (tx >= view->rules().width || ty >= view->rules().height) return {};
    std::string out = "(" + std::to_string(tx) + "," + std::to_string(ty) + ") ";
    std::vector<std::string> items;
    for (const auto& r : view->robots()) {
        if (r.alive && r.x == tx && r.y == ty) {
            std::string n = r.id < 4 ? names[r.id] : r.name;
            items.push_back(n + " E=" + std::to_string(r.energy) + " " + kDirNames[r.dir] +
                            (r.defending ? " [def]" : "") +
                            (r.shieldTicks > 0 ? " [shd " + std::to_string(r.shieldTicks) + "t]" : "") +
                            (r.snared > 0 ? " [snared " + std::to_string(r.snared) + "t]" : ""));
        }
    }
    for (const auto& c : view->clones()) {
        if (c.alive && c.x == tx && c.y == ty) {
            std::string own = c.owner >= 0 && c.owner < 4 ? names[c.owner] : "?";
            items.push_back("clone(" + own + ") E=" + std::to_string(c.energy));
        }
    }
    if (view->isWall(tx, ty)) {
        const int hp = view->wallHp(tx, ty);
        if (hp > 0) items.push_back("built wall HP " + std::to_string(hp) + "/" + std::to_string(view->rules().wallHits));
        else items.push_back("maze wall");
    }
    if (view->hasBattery(tx, ty)) items.push_back("battery");
    const int mo = view->mineAt(tx, ty);
    if (mo >= 0) items.push_back("mine(" + (mo < 4 ? names[mo] : std::to_string(mo)) + ")");
    for (const auto& t : view->turrets())
        if (t.x == tx && t.y == ty) items.push_back("turret(" + (t.owner < 4 ? names[t.owner] : "?") + ")");
    for (const auto& c : view->chargers())
        if (c.x == tx && c.y == ty)
            items.push_back("charger(" + (c.owner < 4 ? names[c.owner] : "?") + ") " + std::to_string(c.left) + "E");
    const int to = view->tripAt(tx, ty);
    if (to >= 0) items.push_back("tripwire(" + (to < 4 ? names[to] : std::to_string(to)) + ")");
    const int so = view->snareAt(tx, ty);
    if (so >= 0) items.push_back("snare(" + (so < 4 ? names[so] : std::to_string(so)) + ")");
    for (const auto& b : view->bombs())
        if (b.x == tx && b.y == ty) {
            const int rem = std::max(0, view->rules().bombFuse - (view->tickCount() - b.placed));
            items.push_back("bomb(" + (b.owner < 4 ? names[b.owner] : "?") + ") " + std::to_string(rem) + "t");
        }
    for (const auto& h : view->harvesters())
        if (h.x == tx && h.y == ty)
            items.push_back("harvester(" + (h.owner < 4 ? names[h.owner] : "?") + ") " + std::to_string(h.left) + "E");
    if (view->isSmoke(tx, ty)) {
        int rem = 0;
        for (const auto& cl : view->clouds())
            for (int i = 0; i < cl.n; ++i)
                if (cl.x[i] == tx && cl.y[i] == ty)
                    rem = std::max(rem, view->rules().smokeTicks - (view->tickCount() - cl.placed));
        items.push_back("smoke(" + std::to_string(std::max(0, rem)) + "t)");
    }
    if (items.empty()) out += "empty";
    else for (size_t i = 0; i < items.size(); ++i) out += (i ? ", " : "") + items[i];
    return out;
}

bool readFileText(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool pickFile(bool save, const char* filter, const char* defExt, std::string& path, const char* initialDir = nullptr) {
    char filename[MAX_PATH] = {};
    if (!path.empty()) std::snprintf(filename, sizeof filename, "%s", path.c_str());
    OPENFILENAMEA ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = filename;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = defExt;
    ofn.lpstrInitialDir = initialDir;
    ofn.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : (OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST));
    if (!(save ? GetSaveFileNameA(&ofn) : GetOpenFileNameA(&ofn))) return false;
    path = filename;
    return true;
}

// Loads and compiles a .gb file; shows a message box on failure.
bool loadScriptFile(std::string& path, std::string& source, Program& prog) {
    if (!pickFile(false, "GridBots Scripts (*.gb)\0*.gb\0All Files (*.*)\0*.*\0", nullptr, path)) return false;
    if (!readFileText(path, source)) {
        MessageBoxA(g.hwnd, "Could not open the selected file.", "Load Error", MB_ICONERROR);
        return false;
    }
    CompileError err;
    if (!compile(source, prog, err)) {
        std::string msg = "Compile error on line " + std::to_string(err.line) + ":\n" + err.message;
        MessageBoxA(g.hwnd, msg.c_str(), "Script Compile Error", MB_ICONERROR);
        return false;
    }
    return true;
}

// Scoring tab: pick a .gb file for outsider or holdout field. Holding Ctrl while clicking adds it (up to 3).
void browseBotListField(const char* fieldKey, const char* label) {
    const bool ctrlHeld = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    std::string path, source;
    Program prog;
    if (!loadScriptFile(path, source, prog)) return; // shows its own error
    HWND edit = nullptr;
    for (auto& f : kFields) if (std::strcmp(f.key, fieldKey) == 0) edit = f.edit;
    if (!edit) return;
    std::string cur = getText(edit);
    int n = 0;
    {
        std::stringstream ss(cur);
        for (std::string part; std::getline(ss, part, ',');)
            if (part.find_first_not_of(" \t") != std::string::npos) ++n;
    }
    const bool add = ctrlHeld && n > 0 && n < 3;
    SetWindowTextA(edit, (add ? cur + ", " + path : path).c_str());
    SendMessageA(edit, EM_SETSEL, 0, -1);
    markScoringDirty(true);
    g.scoringStatus = (add ? "Added " : std::string(label) + " set to ") + fileStem(path) +
                      ".gb. Press Apply. Ctrl+Browse adds a bot (up to 3).";
    invalidatePanel();
}

bool loadBotFromPath(int slotIdx, const std::string& path) {
    std::string source;
    if (!readFileText(path, source)) {
        MessageBoxA(g.hwnd, ("Could not open " + path).c_str(), "Load Error", MB_ICONERROR);
        return false;
    }
    Program prog;
    CompileError err;
    if (!compile(source, prog, err)) {
        std::string msg = "Compile error in " + fileStem(path) + ".gb on line " + std::to_string(err.line) + ":\n" + err.message;
        MessageBoxA(g.hwnd, msg.c_str(), "Script Compile Error", MB_ICONERROR);
        return false;
    }
    g.slots[slotIdx].prog = std::move(prog);
    g.slots[slotIdx].path = path;
    g.slots[slotIdx].source = source;
    g.slots[slotIdx].name = fileStem(path);
    resetMatch();
    return true;
}

void loadBotFromDialog(int slotIdx) {
    setRunning(false);
    std::string path, source;
    Program prog;
    if (!loadScriptFile(path, source, prog)) return;
    g.slots[slotIdx].prog = std::move(prog);
    g.slots[slotIdx].path = path;
    g.slots[slotIdx].source = source;
    g.slots[slotIdx].name = fileStem(path);
    resetMatch();
}

std::vector<fs::path> discoverBotFiles() {
    std::vector<fs::path> found;
    std::set<std::string> seen;
    const fs::path d = g.exeDir;
    const fs::path dirs[] = {fs::path("bots"), d / "bots", d.parent_path().parent_path() / "bots"};
    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (entry.path().extension() != ".gb") continue;
            const std::string stem = entry.path().stem().string();
            if (seen.insert(stem).second) found.push_back(entry.path());
        }
    }
    std::sort(found.begin(), found.end(), [](const fs::path& a, const fs::path& b) {
        return a.stem().string() < b.stem().string();
    });
    return found;
}

void showTab(int tab);

void quickPickBot(int slotIdx, HWND anchor) {
    setRunning(false);
    HMENU m = CreatePopupMenu();
    const char* samples[4] = {"hunter", "scavenger", "camper", "wanderer"};
    for (int i = 0; i < 4; ++i) AppendMenuA(m, MF_STRING, ID_MENU_PICK_BASE + i, (std::string("Built-in: ") + samples[i]).c_str());
    const auto files = discoverBotFiles();
    if (!files.empty()) {
        AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < files.size() && i < 32; ++i)
            AppendMenuA(m, MF_STRING, ID_MENU_PICK_BASE + 10 + (int)i, files[i].filename().string().c_str());
    }
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    const int kCmdView = ID_MENU_PICK_BASE + 100;
    const int kCmdAll4 = ID_MENU_PICK_BASE + 101;
    AppendMenuA(m, MF_STRING, kCmdView, "View script in Code tab");
    AppendMenuA(m, MF_STRING, kCmdAll4, "Copy this bot to all 4 slots");
    RECT r;
    GetWindowRect(anchor, &r);
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom, 0, g.hwnd, nullptr);
    DestroyMenu(m);
    if (cmd >= ID_MENU_PICK_BASE && cmd < ID_MENU_PICK_BASE + 4) {
        const char* name = samples[cmd - ID_MENU_PICK_BASE];
        const char* src = builtinBot(name);
        Program prog;
        CompileError err;
        if (src && compile(src, prog, err)) {
            g.slots[slotIdx].prog = std::move(prog);
            g.slots[slotIdx].source = src;
            g.slots[slotIdx].path.clear();
            g.slots[slotIdx].name = name;
            resetMatch();
        }
    } else if (cmd >= ID_MENU_PICK_BASE + 10 && cmd < ID_MENU_PICK_BASE + 10 + (int)files.size()) {
        loadBotFromPath(slotIdx, files[cmd - (ID_MENU_PICK_BASE + 10)].string());
    } else if (cmd == kCmdView) {
        g.codeSource = 2 + slotIdx;
        g.codeScroll = 0;
        showTab(TAB_CODE);
    } else if (cmd == kCmdAll4) {
        for (int i = 0; i < 4; ++i) if (i != slotIdx) g.slots[i] = g.slots[slotIdx];
        resetMatch();
    }
}

void runQuickMatch100() {
    setRunning(false);
    HCURSOR oldCur = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    const int rounds = 100;
    std::vector<const Program*> progs(4);
    for (int i = 0; i < 4; ++i) progs[i] = &g.slots[i].prog;
    double pts[4] = {}, avgPlace[4] = {};
    int wins[4] = {}, kills[4] = {}, dmg[4] = {};
    long long totalTicks = 0;
    const uint64_t baseSeed = g.seed;
    const int threads = std::min(rounds, std::max(1, defaultThreads()));
    struct Res { double p[4]; int r[4], k[4], d[4], t; };
    std::vector<Res> out(rounds);
    std::atomic<int> next{0};
    auto worker = [&] {
        for (int r; (r = next.fetch_add(1, std::memory_order_relaxed)) < rounds;) {
            Arena a(g.settings.rules, progs, baseSeed + (uint64_t)r);
            while (!a.over()) a.tick();
            const auto rk = a.ranks();
            const auto scPts = scoreBattle(a, g.settings.weights, rk);
            for (int i = 0; i < 4; ++i) {
                out[r].p[i] = scPts[i];
                out[r].r[i] = rk[i];
                out[r].k[i] = a.robots()[i].kills;
                out[r].d[i] = a.robots()[i].damageDealt;
            }
            out[r].t = a.tickCount();
        }
    };
    std::vector<std::thread> pool;
    for (int t = 1; t < threads; ++t) pool.emplace_back(worker);
    worker();
    for (auto& th : pool) th.join();
    for (int r = 0; r < rounds; ++r) {
        int firsts = 0;
        for (int i = 0; i < 4; ++i) firsts += out[r].r[i] == 1 ? 1 : 0;
        for (int i = 0; i < 4; ++i) {
            pts[i] += out[r].p[i];
            avgPlace[i] += out[r].r[i];
            if (out[r].r[i] == 1 && firsts == 1) ++wins[i];
            kills[i] += out[r].k[i];
            dmg[i] += out[r].d[i];
        }
        totalTicks += out[r].t;
    }
    SetCursor(oldCur);
    int order[4] = {0, 1, 2, 3};
    std::sort(order, order + 4, [&](int a, int b) { return pts[a] > pts[b]; });
    std::string msg = "100-round match (seeds " + std::to_string(baseSeed) + ".." + std::to_string(baseSeed + rounds - 1) +
                      ", " + (g.settings.rules.map == MAP_MAZE ? "maze" : "open") +
                      ", avg " + std::to_string((int)(totalTicks / rounds)) + " ticks)\n\n";
    for (int idx = 0; idx < 4; ++idx) {
        const int i = order[idx];
        char buf[160];
        std::snprintf(buf, sizeof buf, "#%d  Slot %d (%s):  %.2f pts/rd  |  %d%% wins  |  avg place %.2f  |  %d kills\n",
                      idx + 1, i + 1, g.slots[i].name.c_str(), pts[i] / rounds, wins[i], avgPlace[i] / rounds, kills[i]);
        msg += buf;
    }
    MessageBoxA(g.hwnd, msg.c_str(), "100-Round Match Results", MB_ICONINFORMATION);
}

void saveReplayDialog() {
    if (!g.arena || !g.replay) return;
    setRunning(false);
    std::string path = "replay.json";
    if (!pickFile(true, "Replay JSON (*.json)\0*.json\0All Files (*.*)\0*.*\0", "json", path)) return;
    std::ofstream f(path, std::ios::binary);
    if (!f) { MessageBoxA(g.hwnd, "Failed to write replay file.", "Save Error", MB_ICONERROR); return; }
    f << g.replay->json(*g.arena);
}

// ---------------------------------------------------------------- tabs
void refreshControlVisibility() {
    for (auto& c : g.ctls) {
        bool vis = c.tab == -1 || c.tab == g.tab || (c.tab == -2 && (g.tab == TAB_BATTLE || g.tab == TAB_EVOLVE));
        if (vis && c.tab == TAB_SCORING && c.subTab >= 0 && c.subTab != g.scoringSubTab) vis = false;
        ShowWindow(c.h, vis ? SW_SHOW : SW_HIDE);
    }
}

void showScoringSubTab(int sub) {
    g.scoringSubTab = std::max(0, std::min(2, sub));
    refreshControlVisibility();
    for (int i = 0; i < 3; ++i) InvalidateRect(GetDlgItem(g.hwnd, ID_SC_SUB_0 + i), nullptr, FALSE);
    invalidatePanel();
}

void showTab(int tab) {
    g.tab = tab;
    refreshControlVisibility();
    if (showcaseTab(tab)) SetTimer(g.hwnd, kShowTimer, (UINT)g.timerMs, nullptr);
    else KillTimer(g.hwnd, kShowTimer);
    if (tab != TAB_BATTLE) setRunning(false);
    for (int i = 0; i < kTabCount; ++i) InvalidateRect(GetDlgItem(g.hwnd, ID_TAB_0 + i), nullptr, FALSE);
    updateControlStates();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- scoring tab
// The Builds dropdown does nothing while build_cost is 0 (building is off), so it is disabled then.
void updateBuildsEnabled() {
    HWND b = GetDlgItem(g.hwnd, ID_SC_BUILDS);
    if (!b) return;
    bool on = true;
    for (auto& f : kFields)
        if (std::strcmp(f.key, "build_cost") == 0 && f.edit)
            on = std::strtol(getText(f.edit).c_str(), nullptr, 10) > 0;
    const BOOL want = on ? TRUE : FALSE;
    if (IsWindowEnabled(b) != want) {
        EnableWindow(b, want);
        InvalidateRect(b, nullptr, FALSE);
    }
}

void loadFieldsFrom(const EvolveSettings& s) {
    g.loadingFields = true;
    g.scoringBase = s;
    auto m = settingsMap(s);
    for (auto& f : kFields) SetWindowTextA(f.edit, m[f.key].c_str());
    g.allowedEdit = s.rules.buildAllowed;
    if (HWND h = GetDlgItem(g.hwnd, ID_SC_BUILDS)) InvalidateRect(h, nullptr, FALSE);
    g.loadingFields = false;
    updateBuildsEnabled();
    markScoringDirty(settingsText(s) != settingsText(g.settings));
}

constexpr int kBuildCount = (int)(sizeof(kBuildNames) / sizeof(kBuildNames[0]));
constexpr int kAllBuildsMask = (1 << kBuildCount) - 1;

std::string buildsButtonText(int mask) {
    int count = 0;
    for (int b = 0; b < kBuildCount; ++b)
        if ((mask >> b) & 1) ++count;
    if (count == kBuildCount) return "All (" + std::to_string(kBuildCount) + "/" + std::to_string(kBuildCount) + ")";
    if (count == 0) return "None (0/" + std::to_string(kBuildCount) + ")";
    return std::to_string(count) + "/" + std::to_string(kBuildCount) + ": " + buildListText(mask);
}

void chooseBuilds(HWND anchor) {
    RECT r;
    GetWindowRect(anchor, &r);
    while (true) {
        HMENU m = CreatePopupMenu();
        const int masked = g.allowedEdit & kAllBuildsMask;
        for (int b = 0; b < kBuildCount; ++b) {
            const UINT flags = MF_STRING | (((masked >> b) & 1) ? MF_CHECKED : MF_UNCHECKED);
            AppendMenuA(m, flags, ID_MENU_BUILD_0 + b, kBuildNames[b]);
        }
        AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuA(m, MF_STRING | (masked == kAllBuildsMask ? MF_GRAYED : 0), ID_MENU_BUILD_ALL, "Enable all");
        AppendMenuA(m, MF_STRING | (masked == 0 ? MF_GRAYED : 0), ID_MENU_BUILD_NONE, "Disable all");
        const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom, 0, g.hwnd, nullptr);
        DestroyMenu(m);
        if (cmd == ID_MENU_BUILD_ALL) g.allowedEdit = kAllBuildsMask;
        else if (cmd == ID_MENU_BUILD_NONE) g.allowedEdit = 0;
        else if (cmd >= ID_MENU_BUILD_0 && cmd < ID_MENU_BUILD_0 + kBuildCount)
            g.allowedEdit ^= 1 << (cmd - ID_MENU_BUILD_0);
        else break;
        InvalidateRect(anchor, nullptr, FALSE);
        UpdateWindow(anchor);
        markScoringDirty(true);
        g.scoringStatus = "Edit values and press Apply.";
        invalidatePanel();
        UpdateWindow(g.hwnd);
    }
}

void choosePreset(HWND anchor) {
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, ID_MENU_PRESET_0 + 0, "Open Classic (no building)");
    AppendMenuA(m, MF_STRING, ID_MENU_PRESET_0 + 1, "Maze Standard (25% walls)");
    AppendMenuA(m, MF_STRING, ID_MENU_PRESET_0 + 2, "Maze + Building (cost 20, all builds)");
    AppendMenuA(m, MF_STRING, ID_MENU_PRESET_0 + 3, "Fast Evolution (60 rounds, quick checks)");
    RECT r;
    GetWindowRect(anchor, &r);
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom, 0, g.hwnd, nullptr);
    DestroyMenu(m);
    if (cmd < ID_MENU_PRESET_0 || cmd > ID_MENU_PRESET_0 + 3) return;
    EvolveSettings s;
    s.seed = g.settings.seed;
    s.threads = g.settings.threads;
    const char* name = "Open Classic";
    s.rules.buildCost = 0; // Open Classic and Maze Standard have no building
    if (cmd == ID_MENU_PRESET_0 + 1) {
        s.rules.map = MAP_MAZE;
        s.rules.wallDensity = 25;
        s.rules.buildCost = 0;
        name = "Maze Standard";
    } else if (cmd == ID_MENU_PRESET_0 + 2) {
        s.rules.map = MAP_MAZE;
        s.rules.wallDensity = 25;
        s.rules.buildCost = 20;
        s.rules.buildAllowed = kAllBuildsMask;
        if (checkBotList("outsider", "hunter, builder").empty()) s.outsider = "hunter, builder";
        name = "Maze + Building";
    } else if (cmd == ID_MENU_PRESET_0 + 3) {
        s.rounds = 60;
        s.outsiderRounds = 15;
        s.confirmRounds = 60;
        s.benchEvery = 10;
        s.benchRounds = 40;
        s.holdoutEvery = 10;
        s.holdoutRounds = 40;
        s.pruneEvery = 10;
        s.pruneRounds = 40;
        name = "Fast Evolution";
    }
    loadFieldsFrom(s);
    markScoringDirty(true);
    g.scoringStatus = std::string("Preset '") + name + "' loaded. Press Apply to use it.";
    invalidatePanel();
}

// The Battle tab's Map button and the Scoring tab's map field show the same setting.
void syncMapControls() {
    for (auto& f : kFields)
        if (std::strcmp(f.key, "map") == 0)
            SetWindowTextA(f.edit, g.settings.rules.map == MAP_MAZE ? "maze" : "open");
    InvalidateRect(g.btnMap, nullptr, FALSE);
}

void saveGuiSettings();
void pushEvent(const std::string& s);

void toggleMap() {
    g.settings.rules.map = g.settings.rules.map == MAP_MAZE ? MAP_OPEN : MAP_MAZE;
    g.scoringBase.rules.map = g.settings.rules.map;
    syncMapControls();
    saveGuiSettings();
    resetMatch();
}

// Reads every field into `out`. On failure names the field.
bool readFields(EvolveSettings& out, std::string& err) {
    EvolveSettings s = g.scoringBase;
    for (auto& f : kFields) {
        if (!applySetting(s, f.key, getText(f.edit), err)) {
            err = std::string(f.label) + ": " + err;
            return false;
        }
    }
    if (s.rounds < 1) { err = "Rounds / gen must be at least 1"; return false; }
    s.rules.buildAllowed = g.allowedEdit;
    s.limits.buildTypes.clear(); // auto: mutation may write whatever the Builds dropdown allows
    if (s.outsiderRounds > 0) {
        const std::string e = checkBotList("Outsider bot(s)", s.outsider);
        if (!e.empty()) { err = e + " (use Browse, or a sample bot: hunter, scavenger, camper, wanderer)"; return false; }
    }
    if (!s.holdout.empty() && s.holdoutRounds > 0) {
        const std::string e = checkBotList("holdout", s.holdout);
        if (!e.empty()) { err = e; return false; }
    }
    out = s;
    return true;
}

// The applied Scoring tab is kept in gridbots_gui.cfg next to the exe, so it survives a restart.
std::string guiSettingsPath() { return (fs::path(g.exeDir) / "gridbots_gui.cfg").string(); }
void saveGuiSettings() { std::ofstream(guiSettingsPath(), std::ios::binary) << settingsText(g.settings); }
void loadGuiSettings() {
    EvolveSettings s = g.settings;
    std::string err;
    if (fs::exists(guiSettingsPath()) && loadSettingsFile(guiSettingsPath(), s, err)) {
        s.limits.buildTypes.clear(); // the GUI has no build_types field: the Builds chips decide
        g.settings = s;
    }
}

void applyScoring() {
    EvolveSettings s;
    std::string err;
    if (!readFields(s, err)) {
        g.scoringStatus = "Not applied. " + err;
        invalidatePanel();
        return;
    }
    const bool rulesChanged = std::memcmp(&g.settings.rules, &s.rules, sizeof(Rules)) != 0;
    g.settings = s;
    g.scoringBase = s;
    markScoringDirty(false);
    saveGuiSettings();
    InvalidateRect(g.btnMap, nullptr, FALSE);
    if (rulesChanged && !g.running) resetMatch();
    g.scoringStatus = "Applied to battles and new runs.";
    if (E.ev) {
        if (E.running) {
            g.scoringStatus += " The running evolution keeps its settings: stop it, then Apply again to change it.";
        } else {
            int nextGen;
            {
                std::lock_guard<std::mutex> lk(E.mx); // never hold the lock across a dialog: painting needs it
                nextGen = E.nextGen;
            }
            const std::string q = "Also use these settings for the loaded run from generation " +
                                  std::to_string(nextGen) + " on?\n\nThe run's seed stays the same. "
                                  "The change is recorded in settings_history.txt.";
            if (MessageBoxA(g.hwnd, q.c_str(), "Apply to run", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                std::lock_guard<std::mutex> lk(E.mx);
                EvolveSettings rs = s;
                rs.seed = E.settings.seed;
                rs.threads = E.settings.threads;
                E.settings = rs;
                E.ev->setSettings(rs);
                runChangeSettings(E.dir, E.nextGen, rs);
                pushEvent("gen " + std::to_string(E.nextGen) + ": settings changed");
                g.scoringStatus = "Applied to battles, new runs and the loaded run.";
            }
        }
    }
    invalidatePanel();
}

// ---------------------------------------------------------------- evolve tab
void postUpdate() {
    if (!E.posted.exchange(true)) {
        if (!PostMessageA(g.hwnd, WM_APP_EVO, 0, 0)) E.posted = false;
    }
}

void pushEvent(const std::string& s) { // caller holds E.mx
    E.events.push_back(s);
    while (E.events.size() > 60) E.events.pop_front();
}

// Evolution threads run below normal priority: they still use every idle cycle, but
// anything you are doing on the PC (and this window) gets the CPU first.
void lowerThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

void evoWorker(int maxSteps) {
    lowerThreadPriority();
    const auto t0 = std::chrono::steady_clock::now();
    int done = 0;
    while (!E.stopReq && (maxSteps < 0 || done < maxSteps)) {
        GenerationResult r = E.ev->step();
        runRecord(E.dir, *E.ev, r);
        ++done;
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const int rounds = std::max(1, E.settings.rounds);
        {
            std::lock_guard<std::mutex> lk(E.mx);
            const Evolver& ev = *E.ev;
            E.nextGen = ev.nextGeneration();
            E.champ = ev.champion();
            E.hasChamp = true;
            E.contestants = ev.contestants();
            for (int i = 0; i < 4; ++i) E.labels[i] = ev.label(i);
            E.contestGen = r.gen;
            E.hist.push_back({r.gen, r.slots[r.winner].points / rounds, r.bench, r.hasBench});
            if (r.hasBench) E.benchPts.emplace_back(r.gen, r.bench);
            if (r.hasHoldout) E.holdoutPts.emplace_back(r.gen, r.holdout);
            if (ev.hasBest()) {
                E.hasBest = true;
                E.bestId = ev.best().id;
                E.bestGen = ev.bestGen();
                E.bestHoldout = ev.bestHoldout();
                E.bestGenome = ev.best();
            }
            auto addHist = [&](const Genome& gn) {
                if (!E.champHist.empty() && E.champHist.back().id == gn.id) return;
                ChampEntry ce;
                ce.gen = r.gen;
                ce.id = gn.id;
                ce.parent = gn.parent;
                ce.tier = gn.parent < 0 ? "starting script" : tierName(gn.origin);
                ce.edits = gn.edits;
                ce.source = gn.source;
                E.champHist.push_back(std::move(ce));
            };
            if (r.changed && r.pruned > 0) addHist(ev.contestants()[r.winner]); // the takeover, before pruning
            addHist(E.champ);
            if (r.failedConfirm > 0 && r.confirmSlot >= 0 && !r.changed) {
                char b[160];
                std::snprintf(b, sizeof b, "gen %d: %s failed confirmation (%+.2f pts, %.1f SE)", r.gen,
                              ev.label(r.confirmSlot).c_str(), r.confirmLead,
                              r.confirmLead / std::max(r.confirmSE, 1e-9));
                pushEvent(b);
            }
            E.rejected += r.failedConfirm;
            E.identical += r.neutralRemutated + r.neutralBarred;
            if (r.hasHoldout)
                pushEvent("gen " + std::to_string(r.gen) + ": holdout " + fmtNum(r.holdout) + " pts/round" +
                          (r.newBest ? ", new best #" + std::to_string(ev.best().id) + " saved to best.gb" : ""));
            if (!r.history.empty()) {
                double sum = 0;
                int losses = 0;
                const HistoryEntry* worst = &r.history[0];
                for (auto& h : r.history) {
                    sum += h.lead;
                    if (h.lead < -2 * h.se) ++losses;
                    if (h.lead < worst->lead) worst = &h;
                }
                char b[200];
                std::snprintf(b, sizeof b, "gen %d: vs %d past champions mean %+.2f, worst %+.2f vs #%d (gen %d), %d clearly behind",
                              r.gen, (int)r.history.size(), sum / r.history.size(), worst->lead, worst->id, worst->gen,
                              losses);
                pushEvent(b);
            }
            if (r.pruned > 0) ++E.prunes;
            if (r.changed) {
                ++E.takeovers;
                ++E.tierWins[std::min(3, (int)ev.contestants()[r.winner].origin)];
                char b[160];
                std::snprintf(b, sizeof b, "gen %d: %s took over (+%.2f pts, %.1f SE)", r.gen,
                              ev.label(r.winner).c_str(), r.slots[r.winner].lead,
                              r.slots[r.winner].lead / std::max(r.slots[r.winner].leadSE, 1e-9));
                pushEvent(b);
            }
            if (r.pruned > 0)
                pushEvent("gen " + std::to_string(r.gen) + ": pruned " + std::to_string(r.pruned) +
                          " dead statements (#" + std::to_string(r.prunedFrom) + " -> #" + std::to_string(E.champ.id) +
                          ")");
            if (r.outsiderRounds > 0) {
                E.lastOutsider = r.slots[r.winner].outPoints / r.outsiderRounds;
                E.hasLastOutsider = true;
            }
            if (r.hasBench) {
                E.lastBench = r.bench;
                E.hasLastBench = true;
                E.lastBenchGen = r.gen;
                pushEvent("gen " + std::to_string(r.gen) + ": benchmark " + fmtNum(r.bench) + " pts/round");
            }
            E.gps = secs > 0 ? done / secs : 0;
        }
        E.dirty.store(true);
        postUpdate();
    }
    {
        std::lock_guard<std::mutex> lk(E.mx);
        pushEvent("stopped before generation " + std::to_string(E.nextGen));
    }
    E.running = false;
    PostMessageA(g.hwnd, WM_APP_EVO_DONE, 0, 0);
}

void startWorker(int maxSteps) {
    if (!E.ev || E.running) return;
    if (E.th.joinable()) E.th.join();
    // Threads can be changed between sessions without affecting results.
    int t = std::atoi(getText(g.evThreads).c_str());
    E.settings.threads = std::max(1, t);
    E.ev->setSettings(E.settings);
    std::string problems;
    if (!E.ev->outsiderError().empty() && E.settings.outsiderRounds > 0)
        problems += "Outsider rounds are off: " + E.ev->outsiderError() + ".\n";
    if (!E.ev->holdoutError().empty() && !E.settings.holdout.empty() && E.settings.holdoutRounds > 0)
        problems += "The held-out check is off: " + E.ev->holdoutError() + ".\n";
    static std::string warned; // ask once per run and problem, not on every Step
    if (!problems.empty() && warned != E.dir + problems) {
        const std::string q = problems + "\nWithout them the run only plays its own mutants and tends to drift. "
                              "Fix the name on the Scoring tab (Browse picks a file), Apply it to the run, "
                              "then start again.\n\nStart anyway?";
        if (MessageBoxA(g.hwnd, q.c_str(), "Opponents missing", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
        warned = E.dir + problems;
        {
            std::lock_guard<std::mutex> lk(E.mx);
            pushEvent(problems.substr(0, problems.size() - 1));
        }
    }
    E.stopReq = false;
    E.dirty.store(false);
    E.posted.store(false);
    E.running = true;
    E.th = std::thread(evoWorker, maxSteps);
    updateControlStates();
    InvalidateRect(g.evAuto, nullptr, FALSE);
}

void stopWorker() {
    E.stopReq = true;
    InvalidateRect(g.evAuto, nullptr, FALSE);
}

void openRunFolder() {
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        dir = E.dir;
    }
    if (dir.empty()) {
        dir = (fs::path(g.exeDir) / "runs").string();
        std::error_code ec;
        fs::create_directories(dir, ec);
    }
    ShellExecuteA(g.hwnd, "open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void resetEvoSnapshot() {
    std::lock_guard<std::mutex> lk(E.mx);
    E.hist.clear();
    E.benchPts.clear();
    E.holdoutPts.clear();
    E.hasBest = false;
    E.bestId = -1;
    E.bestGen = -1;
    E.bestHoldout = 0;
    E.bestGenome = Genome();
    E.events.clear();
    g.eventsScroll = 0;
    E.takeovers = 0;
    for (int& w : E.tierWins) w = 0;
    E.lastBench = 0;
    E.hasLastBench = false;
    E.lastBenchGen = -1;
    E.lastOutsider = 0;
    E.hasLastOutsider = false;
    E.rejected = 0;
    E.prunes = 0;
    E.identical = 0;
    E.gps = 0;
    E.contestGen = -1;
    E.hasChamp = false;
    E.champHist.clear();
    ++g.runEpoch;
    g.diffEpoch = -1;
    S.arena.reset();
    S.gen = -1;
}

std::string startDescription() {
    if (g.startMode == 1) return "all four battle bots (" + g.slots[0].name + ", " + g.slots[1].name + ", " +
                                 g.slots[2].name + ", " + g.slots[3].name + ")";
    if (g.startMode == 2) return fileStem(g.startFile) + ".gb";
    return g.slots[0].name + " (battle slot 1)";
}

bool newRun() {
    if (E.running) return false;
    {
        // Values typed on the Scoring tab only count after Apply. Ask instead of silently
        // starting with the older applied values.
        EvolveSettings typed;
        std::string err;
        if (!readFields(typed, err)) {
            const std::string q = "The Scoring tab has a value that is not valid:\n" + err +
                                  "\n\nStart the run with the last applied settings?";
            if (MessageBoxA(g.hwnd, q.c_str(), "New run", MB_OKCANCEL | MB_ICONWARNING) != IDOK) return false;
        } else if (settingsText(typed) != settingsText(g.settings)) {
            const int a = MessageBoxA(g.hwnd,
                                      "The Scoring tab has changes that were not applied.\n\n"
                                      "Yes: apply them and use them for this run\n"
                                      "No: use the last applied settings",
                                      "New run", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (a == IDCANCEL) return false;
            if (a == IDYES) {
                g.settings = typed;
                saveGuiSettings();
                g.scoringStatus = "Applied to battles and new runs.";
            }
        }
    }
    std::vector<std::string> srcs;
    if (g.startMode == 2) srcs.push_back(g.startFileSource);
    else if (g.startMode == 1) for (auto& s : g.slots) srcs.push_back(s.source);
    else srcs.push_back(g.slots[0].source);

    EvolveSettings s = g.settings;
    { // a starting script over the size limits gets almost no valid mutations: offer to raise them
        int needStmts = 0, needDepth = 0;
        for (auto& src : srcs) {
            Block ast;
            CompileError pe;
            if (!parse(src, ast, pe)) continue;
            needStmts = std::max(needStmts, countStatements(ast));
            needDepth = std::max(needDepth, blockDepth(ast));
        }
        if (needStmts > s.limits.maxStatements || needDepth > s.limits.maxDepth) {
            const int newStmts = std::max(s.limits.maxStatements, needStmts + 50);
            const int newDepth = std::max(s.limits.maxDepth, needDepth);
            const std::string msg = "The starting script has " + std::to_string(needStmts) + " statements, nested " +
                                    std::to_string(needDepth) + " deep. The limits are max_statements = " +
                                    std::to_string(s.limits.maxStatements) + " and max_depth = " +
                                    std::to_string(s.limits.maxDepth) +
                                    ", and a mutant over them is rejected, so this run would barely change.\n\n"
                                    "Raise them to max_statements = " + std::to_string(newStmts) + " and max_depth = " +
                                    std::to_string(newDepth) + " for this run?\n\nYes = raise, No = keep the limits.";
            const int ans = MessageBoxA(g.hwnd, msg.c_str(), "New run", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (ans == IDCANCEL) return false;
            if (ans == IDYES) {
                s.limits.maxStatements = newStmts;
                s.limits.maxDepth = newDepth;
            }
        }
    }
    std::string seedText = getText(g.evSeed);
    s.seed = seedText.empty() ? makeRandomSeed() : std::strtoull(seedText.c_str(), nullptr, 10);
    SetWindowTextA(g.evSeed, std::to_string(s.seed).c_str());
    s.threads = std::max(1, std::atoi(getText(g.evThreads).c_str()));

    const fs::path base = fs::path(g.exeDir) / "runs";
    fs::path dir = base / ("run_" + std::to_string(s.seed));
    for (int n = 2; fs::exists(dir); ++n) dir = base / ("run_" + std::to_string(s.seed) + "_" + std::to_string(n));

    auto ev = std::make_unique<Evolver>(s);
    std::string err;
    if (!ev->start(srcs, err) || !runCreate(dir.string(), s, err)) {
        MessageBoxA(g.hwnd, err.c_str(), "New run", MB_ICONERROR);
        return false;
    }
    if (E.th.joinable()) E.th.join();
    resetEvoSnapshot();
    E.ev = std::move(ev);
    E.dir = dir.string();
    E.settings = s;
    g.codeIndex = -1;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        E.nextGen = 0;
        E.champ = E.ev->champion();
        E.hasChamp = true;
        pushEvent("new run, seed " + std::to_string(s.seed) + ", start: " + startDescription());
    }
    invalidatePanel();
    return true;
}

// Rebuilds the chart history and takeover counts from log.csv.
void loadHistory(const std::string& dir) {
    std::ifstream f(fs::path(dir) / "log.csv");
    std::string line;
    std::getline(f, line); // header
    std::lock_guard<std::mutex> lk(E.mx);
    while (std::getline(f, line)) {
        std::vector<std::string> c;
        std::stringstream ss(line);
        std::string cell;
        while (std::getline(ss, cell, ',')) c.push_back(cell);
        if (c.size() < 22) continue;
        HistPt p;
        p.gen = std::atoi(c[0].c_str());
        const int winner = std::max(0, std::min(3, std::atoi(c[3].c_str())));
        p.champPpr = std::atof(c[5 + 4 * winner].c_str());
        p.hasBench = c.size() > 22 && !c[22].empty();
        p.bench = p.hasBench ? std::atof(c[22].c_str()) : 0.0;
        E.hist.push_back(p);
        if (c[2] == "1") {
            ++E.takeovers;
            const std::string lab = c[4 + 4 * winner];
            if (lab.rfind("micro", 0) == 0) ++E.tierWins[(int)Tier::Micro];
            else if (lab.rfind("local", 0) == 0) ++E.tierWins[(int)Tier::Local];
            else if (lab.rfind("macro", 0) == 0) ++E.tierWins[(int)Tier::Macro];
        }
        if (p.hasBench) {
            E.benchPts.emplace_back(p.gen, p.bench);
            E.lastBench = p.bench; E.hasLastBench = true; E.lastBenchGen = p.gen;
        }
        // columns added with outsider rounds, confirmation and pruning (older logs stop at 23)
        if (c.size() > 23 + (size_t)winner && !c[23 + winner].empty()) {
            E.lastOutsider = std::atof(c[23 + winner].c_str());
            E.hasLastOutsider = true;
        }
        if (c.size() > 28 && c[28] == "0") ++E.rejected;
        if (c.size() > 30 && std::atoi(c[30].c_str()) > 0) ++E.prunes;
    }
}

void loadChecksCsv(const std::string& dir) {
    std::ifstream f(fs::path(dir) / "checks.csv");
    if (!f) return;
    std::string line;
    std::getline(f, line); // header
    std::lock_guard<std::mutex> lk(E.mx);
    while (std::getline(f, line)) {
        const size_t c1 = line.find(',');
        if (c1 == std::string::npos) continue;
        const size_t c2 = line.find(',', c1 + 1);
        if (c2 == std::string::npos) continue;
        const size_t c3 = line.find(',', c2 + 1);
        const std::string hs = c3 == std::string::npos ? line.substr(c2 + 1) : line.substr(c2 + 1, c3 - c2 - 1);
        if (hs.empty()) continue;
        char* end = nullptr;
        const double h = std::strtod(hs.c_str(), &end);
        if (end == hs.c_str()) continue;
        E.holdoutPts.emplace_back(std::atoi(line.c_str()), h);
    }
}

// Plain string parsing (no scanf): portable, and no sscanf_s buffer-size pitfalls.
// "gen_000123_id_456.gb" -> gen 123, id 456
bool parseChampionFileName(const std::string& name, int& gen, int& id) {
    const size_t idPos = name.find("_id_");
    if (name.rfind("gen_", 0) != 0 || idPos == std::string::npos || name.size() < 3 ||
        name.compare(name.size() - 3, 3, ".gb") != 0)
        return false;
    gen = std::atoi(name.c_str() + 4);
    id = std::atoi(name.c_str() + idPos + 4);
    return true;
}

// "# born in generation 12 as a micro variant of #34" -> tier "micro", parent 34
bool parseBornLine(const std::string& line, std::string& tier, int& parent) {
    static const std::string a = "# born in generation ", b = " as a ", c = " variant of #";
    if (line.rfind(a, 0) != 0) return false;
    const size_t pb = line.find(b), pc = line.find(c);
    if (pb == std::string::npos || pc == std::string::npos || pc < pb) return false;
    tier = line.substr(pb + b.size(), pc - pb - b.size());
    parent = std::atoi(line.c_str() + pc + c.size());
    return true;
}

// Reads champions/gen_XXXXXX_id_N.gb so the Code tab can browse a resumed run's history.
void loadChampionFiles(const std::string& dir, int nextGen) {
    std::vector<ChampEntry> list;
    std::error_code ec;
    for (auto& f : fs::directory_iterator(fs::path(dir) / "champions", ec)) {
        int gen = 0, id = 0;
        const std::string name = f.path().filename().string();
        if (!parseChampionFileName(name, gen, id)) continue;
        if (nextGen > 0 && gen >= nextGen) continue; // ignore crash-leftover files past state.txt
        std::ifstream in(f.path(), std::ios::binary);
        ChampEntry ce;
        ce.gen = gen;
        ce.id = id;
        ce.tier = "starting script";
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty() && line[0] == '#') {
                std::string tier;
                int parent = -1;
                if (parseBornLine(line, tier, parent)) {
                    ce.tier = tier;
                    ce.parent = parent;
                } else if (line.rfind("# edits: ", 0) == 0) ce.edits = line.substr(9);
                continue;
            }
            if (ce.source.empty() && line.empty()) continue;
            ce.source += line + "\n";
        }
        list.push_back(std::move(ce));
    }
    std::sort(list.begin(), list.end(), [](const ChampEntry& a, const ChampEntry& b) {
        return a.gen != b.gen ? a.gen < b.gen : a.id < b.id; // a takeover and its pruned copy share a generation
    });
    std::lock_guard<std::mutex> lk(E.mx);
    E.champHist = std::move(list);
}

void resumeRun() {
    if (E.running) return;
    std::string path;
    const std::string runsDir = (fs::path(g.exeDir) / "runs").string();
    if (!pickFile(false, "GridBots run (state.txt)\0state.txt\0", nullptr, path, runsDir.c_str())) return;
    const std::string dir = fs::path(path).parent_path().string();
    EvolveSettings s;
    int nextGen = 0, nextId = 0;
    Genome champ;
    std::string err;
    int prunedId = -1;
    if (!runLoad(dir, s, nextGen, nextId, champ, err, &prunedId)) {
        MessageBoxA(g.hwnd, err.c_str(), "Resume run", MB_ICONERROR);
        return;
    }
    s.threads = std::max(1, std::atoi(getText(g.evThreads).c_str()));
    if (E.th.joinable()) E.th.join();
    resetEvoSnapshot();
    E.ev = std::make_unique<Evolver>(s);
    E.ev->resume(nextGen, nextId, champ, prunedId);
    runLoadArchive(dir, *E.ev);
    runLoadBest(dir, *E.ev);
    E.dir = dir;
    E.settings = s;
    SetWindowTextA(g.evSeed, std::to_string(s.seed).c_str());
    loadHistory(dir);
    loadChecksCsv(dir);
    loadChampionFiles(dir, nextGen);
    g.codeIndex = -1;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        E.nextGen = nextGen;
        E.champ = champ;
        E.hasChamp = true;
        pushEvent("resumed at generation " + std::to_string(nextGen) + ", champion #" + std::to_string(champ.id));
        if (E.ev->hasBest()) {
            E.hasBest = true;
            E.bestId = E.ev->best().id;
            E.bestGen = E.ev->bestGen();
            E.bestHoldout = E.ev->bestHoldout();
            E.bestGenome = E.ev->best();
            pushEvent("best so far #" + std::to_string(E.ev->best().id) + ", holdout " + fmtNum(E.ev->bestHoldout()) +
                      " (gen " + std::to_string(E.ev->bestGen()) + "), in best.gb");
        }
    }
    updateControlStates();
    invalidatePanel();
}

void chooseStart() {
    if (E.running) return;
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING | (g.startMode == 0 ? MF_CHECKED : 0), ID_MENU_SLOT1,
                ("Battle slot 1 (" + g.slots[0].name + ")").c_str());
    AppendMenuA(m, MF_STRING | (g.startMode == 1 ? MF_CHECKED : 0), ID_MENU_ALL4,
                "All four battle bots (generation 0 only)");
    AppendMenuA(m, MF_STRING | (g.startMode == 2 ? MF_CHECKED : 0), ID_MENU_FILE, "Choose a .gb file...");
    // Sample starting scripts found in a bots folder (next to the exe, or the repo's bots folder).
    fs::path protPath;
    for (const auto& f : discoverBotFiles())
        if (f.stem().string() == "protective") protPath = f;
    const bool protChecked = g.startMode == 2 && fileStem(g.startFile) == "protective";
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING | (protPath.empty() ? MF_GRAYED : 0) | (protChecked ? MF_CHECKED : 0), ID_MENU_PROTECTIVE,
                protPath.empty() ? "Sample: protective.gb (not found in a bots folder)"
                                 : "Sample: protective.gb (defensive: walls, shield, shockwave)");
    RECT r;
    GetWindowRect(g.evFrom, &r);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom, 0, g.hwnd, nullptr);
    DestroyMenu(m);
    if (cmd == ID_MENU_SLOT1) g.startMode = 0;
    else if (cmd == ID_MENU_ALL4) g.startMode = 1;
    else if (cmd == ID_MENU_FILE) {
        std::string path, src;
        Program p;
        if (loadScriptFile(path, src, p)) {
            g.startMode = 2;
            g.startFile = path;
            g.startFileSource = src;
        }
    } else if (cmd == ID_MENU_PROTECTIVE && !protPath.empty()) {
        std::string src;
        Program p;
        CompileError err;
        if (!readFileText(protPath.string(), src)) {
            MessageBoxA(g.hwnd, ("Could not open " + protPath.string()).c_str(), "Start from", MB_ICONERROR);
        } else if (!compile(src, p, err)) {
            const std::string msg = protPath.string() + "\nCompile error on line " + std::to_string(err.line) + ":\n" + err.message;
            MessageBoxA(g.hwnd, msg.c_str(), "Script Compile Error", MB_ICONERROR);
        } else {
            g.startMode = 2;
            g.startFile = protPath.string();
            g.startFileSource = src;
        }
    }
    InvalidateRect(g.evFrom, nullptr, FALSE);
    invalidatePanel();
}

// Copies the latest generation's round 1 into the Battle tab, exactly as it was scored.
void watchGeneration() {
    std::array<Genome, 4> c;
    std::array<std::string, 4> labels;
    int gen;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        gen = E.contestGen;
        if (gen >= 0) {
            c = E.contestants;
            labels = E.labels;
        }
    }
    if (gen < 0) {
        MessageBoxA(g.hwnd, "Run at least one generation first.", "Watch", MB_ICONINFORMATION);
        return;
    }
    int order[4];
    const uint64_t seed = roundSetup(E.settings, gen, 0, order);
    for (int i = 0; i < 4; ++i) {
        g.slots[i].prog = c[order[i]].prog;
        g.slots[i].source = c[order[i]].source;
        g.slots[i].name = labels[order[i]];
        g.slots[i].path.clear();
    }
    g.settings.rules = E.settings.rules; // same rules (and map), so the battle replays exactly
    loadFieldsFrom(g.settings);
    saveGuiSettings();
    InvalidateRect(g.btnMap, nullptr, FALSE);
    SetWindowTextA(g.editSeed, std::to_string(seed).c_str());
    showTab(TAB_BATTLE);
    resetMatch();
}

void championToBattle() {
    Genome champ;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        if (!E.hasChamp) return;
        champ = E.champ;
    }
    g.slots[0].prog = champ.prog;
    g.slots[0].source = champ.source;
    g.slots[0].name = "champ#" + std::to_string(champ.id);
    g.slots[0].path.clear();
    showTab(TAB_BATTLE);
    resetMatch();
}

void bestToBattle() {
    Genome best;
    bool have = false;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        if (E.hasBest) { best = E.bestGenome; have = true; }
    }
    if (!have) {
        MessageBoxA(g.hwnd, "No best held-out champion saved yet.\nRun until the first held-out check completes.",
                    "Best > Battle", MB_ICONINFORMATION);
        return;
    }
    g.slots[0].prog = best.prog;
    g.slots[0].source = best.source;
    g.slots[0].name = "best#" + std::to_string(best.id);
    g.slots[0].path.clear();
    showTab(TAB_BATTLE);
    resetMatch();
}

// Starts the next showcase battle from the newest generation available.
void nextShowcase() {
    std::array<Genome, 4> c;
    std::array<std::string, 4> labels;
    int gen;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        if (E.contestGen < 0) return;
        c = E.contestants;
        labels = E.labels;
        gen = E.contestGen;
    }
    S.round = gen == S.gen ? (S.round + 1) % std::max(1, E.settings.rounds) : 0;
    int order[4];
    const uint64_t seed = roundSetup(E.settings, gen, S.round, order);
    std::vector<const Program*> ptrs(4);
    for (int i = 0; i < 4; ++i) {
        S.progs[i] = c[order[i]].prog;
        S.names[i] = labels[order[i]];
    }
    for (int i = 0; i < 4; ++i) ptrs[i] = &S.progs[i];
    S.arena = std::make_unique<Arena>(E.settings.rules, ptrs, seed);
    ++g.showArenaTag;
    S.gen = gen;
    S.holdFrames = 0;
}

void showcaseTick() {
    if (g.showcasePaused) return;
    if (!S.arena) {
        nextShowcase();
        if (S.arena) invalidateShowcaseArea();
        return;
    }
    if (S.arena->over()) {
        if (++S.holdFrames * g.timerMs > 1500) { // pause on the result briefly without redrawing while frozen
            nextShowcase();
            invalidateShowcaseArea();
        }
        return;
    }
    for (int i = 0; i < g.ticksPerFrame && !S.arena->over(); ++i) S.arena->tick();
    invalidateShowcaseArea();
}

// ---------------------------------------------------------------- code tab model
struct CodeView {
    bool have = false;
    bool isChamp = true;
    std::string titleOverride;
    std::string subOverride;
    ChampEntry cur;
    int prevId = -1;
    int index = 0, total = 0;
    std::vector<std::string> lines;
    std::vector<char> added; // per line: new since the previous champion
    int addedCount = 0, removedCount = 0;
};

std::vector<std::string> splitLines(const std::string& t) {
    std::vector<std::string> out;
    std::string line;
    std::istringstream in(t);
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
    }
    return out;
}

// Line-level diff (longest common subsequence): marks lines of `b` that are not in `a`.
void diffLines(const std::vector<std::string>& a, const std::vector<std::string>& b, std::vector<char>& added,
               int& addedCount, int& removedCount) {
    const size_t n = a.size(), m = b.size();
    std::vector<int> L((n + 1) * (m + 1), 0);
    auto at = [&](size_t i, size_t j) -> int& { return L[i * (m + 1) + j]; };
    for (size_t i = n; i-- > 0;)
        for (size_t j = m; j-- > 0;)
            at(i, j) = a[i] == b[j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
    added.assign(m, 1);
    size_t i = 0, j = 0;
    while (i < n && j < m) {
        if (a[i] == b[j]) { added[j] = 0; ++i; ++j; }
        else if (at(i + 1, j) >= at(i, j + 1)) ++i;
        else ++j;
    }
    const int common = at(0, 0);
    addedCount = (int)m - common;
    removedCount = (int)n - common;
}

// Syntax colours for the code view (recognizes keywords, actions, functions, senses, build types, numbers, constants, # comments).
uint32_t tokenColor(const std::string& w) {
    std::string lo = w;
    for (char& ch : lo) ch = (char)std::tolower((unsigned char)ch);
    static const std::set<std::string> kw = {"if", "elif", "else", "end", "while", "break", "then", "and", "or", "not"};
    static const std::set<std::string> act = {"move", "turn", "scan", "attack", "defend", "refuel", "wait", "build",
                                              "left", "right", "back", "ahead", "forward", "at"};
    static const std::set<std::string> fn = {"rand", "abs", "min", "max", "dist", "mem"};
    static const std::set<std::string> sense = {"x", "y", "dir", "energy", "seen", "seen_dir", "ok", "attacked",
                                                "hit_dir", "tick", "alive", "width", "height", "maxenergy",
                                                "tripx", "tripy", "clone", "isshielded"};
    static const std::set<std::string> cnst = {"empty", "wall", "battery", "enemy", "mine", "turret", "decoy",
                                               "charger", "tripwire", "smoke", "portal", "shockwave", "snare",
                                               "bomb", "harvester", "harvestor", "shield",
                                               "north", "east", "south", "west"};
    if (kw.count(lo)) return 0xd98bff;
    if (act.count(lo)) return 0x5aa2ff;
    if (fn.count(lo)) return 0x77ffdd;
    if (sense.count(lo)) return P_SENSE;
    if (cnst.count(lo)) return P_BATTERY;
    if (!w.empty() && std::isdigit((unsigned char)w[0])) return 0x4ee08a;
    return P_TEXT;
}

std::vector<CodeRun> tokenizeLine(const std::string& t) {
    std::vector<CodeRun> runs;
    auto push = [&](const std::string& s, uint32_t col) {
        if (!runs.empty() && runs.back().col == col) runs.back().text += s;
        else runs.push_back({s, col});
    };
    size_t k = 0;
    while (k < t.size()) {
        unsigned char ch = (unsigned char)t[k];
        if (ch == '#') {
            push(t.substr(k), P_COMMENT);
            break;
        }
        if (std::isalnum(ch) || ch == '_') {
            size_t start = k;
            while (k < t.size() && (std::isalnum((unsigned char)t[k]) || t[k] == '_')) ++k;
            std::string tok = t.substr(start, k - start);
            push(tok, tokenColor(tok));
        } else {
            size_t start = k;
            const uint32_t col = ch == ' ' || ch == '\t' ? P_TEXT : P_MUTED;
            ++k;
            while (k < t.size() && t[k] != '#' && !(std::isalnum((unsigned char)t[k]) || t[k] == '_') &&
                   ((t[k] == ' ' || t[k] == '\t') == (ch == ' ' || ch == '\t')))
                ++k;
            push(t.substr(start, k - start), col);
        }
    }
    return runs;
}

CodeView codeView() {
    CodeView v;
    std::string prevSource;
    std::string cacheKey;
    if (g.codeSource >= 2 && g.codeSource <= 5) {
        const int si = g.codeSource - 2;
        v.isChamp = false;
        v.have = true;
        v.cur.id = -(si + 1);
        v.cur.source = g.slots[si].source;
        v.titleOverride = "Battle Slot " + std::to_string(si + 1) + ": " + g.slots[si].name;
        v.subOverride = g.slots[si].path.empty() ? "built-in / memory script" : g.slots[si].path;
        cacheKey = "slot" + std::to_string(si) + ":" + std::to_string(v.cur.source.size());
    } else if (g.codeSource == 1) {
        std::lock_guard<std::mutex> lk(E.mx);
        v.isChamp = false;
        if (E.hasBest) {
            v.have = true;
            v.cur.id = E.bestId;
            v.cur.gen = E.bestGen;
            v.cur.parent = E.bestGenome.parent;
            v.cur.tier = E.bestGenome.parent < 0 ? "starting script" : tierName(E.bestGenome.origin);
            v.cur.edits = E.bestGenome.edits;
            v.cur.source = E.bestGenome.source;
            v.titleOverride = "Best Held-Out: #" + std::to_string(E.bestId) + " (gen " + std::to_string(E.bestGen) + ")";
            v.subOverride = "holdout " + fmtNum(E.bestHoldout) + " pts/round   (" + std::to_string(countStatements(E.bestGenome.ast)) + " statements)";
            cacheKey = "best:" + std::to_string(E.bestId);
        }
    } else {
        std::lock_guard<std::mutex> lk(E.mx);
        v.total = (int)E.champHist.size();
        if (v.total > 0) {
            v.index = g.codeIndex < 0 ? v.total - 1 : std::min(g.codeIndex, v.total - 1);
            v.cur = E.champHist[v.index];
            if (v.index > 0) {
                prevSource = E.champHist[v.index - 1].source;
                v.prevId = E.champHist[v.index - 1].id;
            }
            v.have = true;
        } else if (E.hasChamp) { // new run, nothing played yet
            v.cur.id = E.champ.id;
            v.cur.parent = E.champ.parent;
            v.cur.tier = "starting script";
            v.cur.source = E.champ.source;
            v.have = true;
        }
        cacheKey = "champ:" + std::to_string(v.cur.id);
    }
    if (!v.have) return v;
    v.lines = splitLines(v.cur.source);
    if (v.isChamp) {
        if (g.diffEpoch != g.runEpoch || g.diffId != v.cur.id || g.diffPrev != v.prevId) {
            if (v.prevId >= 0) diffLines(splitLines(prevSource), v.lines, g.diffAdded, g.diffA, g.diffR);
            else { g.diffAdded.assign(v.lines.size(), 0); g.diffA = g.diffR = 0; }
            g.diffEpoch = g.runEpoch;
            g.diffId = v.cur.id;
            g.diffPrev = v.prevId;
        }
        v.added = g.diffAdded;
        if (v.added.size() < v.lines.size()) v.added.resize(v.lines.size(), 0);
        v.addedCount = g.diffA;
        v.removedCount = g.diffR;
    } else {
        v.added.assign(v.lines.size(), 0);
    }
    if (gTokCache.epoch != g.runEpoch || gTokCache.id != v.cur.id || gTokCache.sourceKey != cacheKey ||
        gTokCache.lines.size() != v.lines.size()) {
        gTokCache.epoch = g.runEpoch;
        gTokCache.id = v.cur.id;
        gTokCache.sourceKey = cacheKey;
        gTokCache.lines.clear();
        gTokCache.lines.reserve(v.lines.size());
        for (const auto& ln : v.lines) gTokCache.lines.push_back(tokenizeLine(ln));
    }
    return v;
}

int codeVisibleLines() { return (kClientH - 12 - kCodeY - 16) / kCodeLineH; }

void clampCodeScroll(const CodeView& v) {
    const int maxScroll = std::max(0, (int)v.lines.size() - codeVisibleLines());
    g.codeScroll = std::max(0, std::min(g.codeScroll, maxScroll));
}

void codeNavigate(int id) {
    if (g.codeSource != 0) { g.codeSource = 0; g.codeScroll = 0; }
    int total;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        total = (int)E.champHist.size();
    }
    if (total == 0) return;
    int idx = g.codeIndex < 0 ? total - 1 : std::min(g.codeIndex, total - 1);
    if (id == ID_CODE_OLDER) g.codeIndex = total <= 1 ? -1 : std::max(0, idx - 1);
    else if (id == ID_CODE_NEWER) g.codeIndex = idx + 1 >= total - 1 ? -1 : idx + 1;
    else if (id == ID_CODE_LATEST) g.codeIndex = -1;
    InvalidateRect(GetDlgItem(g.hwnd, ID_CODE_LATEST), nullptr, FALSE);
    InvalidateRect(GetDlgItem(g.hwnd, ID_CODE_SOURCE), nullptr, FALSE);
    invalidatePanel();
}

void codeCopy() {
    CodeView v = codeView();
    if (!v.have) return;
    copyToClipboard(v.cur.source);
}

void chooseCodeSource(HWND anchor) {
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING | (g.codeSource == 0 ? MF_CHECKED : 0), ID_MENU_CODE_SRC_0 + 0, "Evolution champions");
    AppendMenuA(m, MF_STRING | (g.codeSource == 1 ? MF_CHECKED : 0), ID_MENU_CODE_SRC_0 + 1, "Best held-out (best.gb)");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    for (int i = 0; i < 4; ++i)
        AppendMenuA(m, MF_STRING | (g.codeSource == 2 + i ? MF_CHECKED : 0), ID_MENU_CODE_SRC_0 + 2 + i,
                    ("Battle slot " + std::to_string(i + 1) + ": " + g.slots[i].name).c_str());
    RECT r;
    GetWindowRect(anchor, &r);
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom, 0, g.hwnd, nullptr);
    DestroyMenu(m);
    if (cmd >= ID_MENU_CODE_SRC_0 && cmd <= ID_MENU_CODE_SRC_0 + 5) {
        g.codeSource = cmd - ID_MENU_CODE_SRC_0;
        g.codeScroll = 0;
        InvalidateRect(anchor, nullptr, FALSE);
        InvalidateRect(GetDlgItem(g.hwnd, ID_CODE_LATEST), nullptr, FALSE);
        invalidatePanel();
    }
}

void codeSave() {
    CodeView v = codeView();
    if (!v.have) return;
    std::string path = v.isChamp ? ("champion_" + std::to_string(v.cur.id) + ".gb")
                                 : (g.codeSource == 1 ? "best_" + std::to_string(v.cur.id) + ".gb"
                                                      : g.slots[g.codeSource - 2].name + ".gb");
    if (!pickFile(true, "GridBots Scripts (*.gb)\0*.gb\0All Files (*.*)\0*.*\0", "gb", path)) return;
    std::ofstream f(path, std::ios::binary);
    if (v.isChamp) {
        f << "# GridBots champion #" << v.cur.id << " (generation " << v.cur.gen << ", " << v.cur.tier << ")\n";
        if (!v.cur.edits.empty()) f << "# edits: " << v.cur.edits << "\n";
        f << "\n";
    }
    f << v.cur.source;
    f.close();
    if (!f) MessageBoxA(g.hwnd, "Failed to save script file.", "Save Error", MB_ICONERROR);
}

// ---------------------------------------------------------------- drawing
// The arena floor, grid lines and permanent maze walls only change when the battle/map does,
// so they are drawn once into a bitmap and copied every frame (built walls are drawn dynamically).
struct ArenaBackground {
    std::unique_ptr<gp::Bitmap> bmp;
    uint64_t tag = 0;
    int wallW = 0, wallH = 0;
    bool isShow = false;
} gBg;

void drawArenaStatic(gp::Graphics& gr, const std::vector<char>& wg, int W, int H) {
    gp::SolidBrush bg(gc(P_BG));
    gr.FillRectangle(&bg, 0, 0, kGridX * 2 + kGridPx, kGridY * 2 + kGridPx);
    prepGraphics(gr);
    fillRound(gr, P_ARENA, kGridX, kGridY, kGridPx, kGridPx, 6);
    gr.SetSmoothingMode(gp::SmoothingModeNone);
    gp::Pen gridPen(gc(P_GRID), 1);
    for (int i = 1; i < 40; ++i) {
        int p = i * kCell;
        gr.DrawLine(&gridPen, kGridX + p, kGridY, kGridX + p, kGridY + kGridPx - 1);
        gr.DrawLine(&gridPen, kGridX, kGridY + p, kGridX + kGridPx - 1, kGridY + p);
    }
    if (wg.empty()) return;
    auto cellX = [&](int tx) { return (float)(kGridX + tx * kCell); };
    auto cellY = [&](int ty) { return (float)(kGridY + ty * kCell); };
    { // dark fill, bright edge where a wall meets the floor
        auto wall = [&](int tx, int ty) { return tx >= 0 && ty >= 0 && tx < W && ty < H && wg[ty * W + tx]; };
        gp::SolidBrush wb(gc(P_WALL));
        gp::Pen edge(gc(P_WALL_EDGE), 2);
        for (int ty = 0; ty < H && ty < 40; ++ty)
            for (int tx = 0; tx < W && tx < 40; ++tx)
                if (wg[ty * W + tx]) gr.FillRectangle(&wb, (INT)cellX(tx), (INT)cellY(ty), kCell, kCell);
        for (int ty = 0; ty < H && ty < 40; ++ty)
            for (int tx = 0; tx < W && tx < 40; ++tx) {
                if (!wg[ty * W + tx]) continue;
                const int l = (int)cellX(tx) + 1, t = (int)cellY(ty) + 1, r = l + kCell - 2, b = t + kCell - 2;
                if (!wall(tx, ty - 1)) gr.DrawLine(&edge, l, t, r, t);
                if (!wall(tx, ty + 1)) gr.DrawLine(&edge, l, b, r, b);
                if (!wall(tx - 1, ty)) gr.DrawLine(&edge, l, t, l, b);
                if (!wall(tx + 1, ty)) gr.DrawLine(&edge, r, t, r, b);
            }
    }
}

void drawArena(gp::Graphics& gr, const Arena* view, bool isShow) {
    const int W = view ? view->rules().width : 40, H = view ? view->rules().height : 40;
    const int bw = kGridX * 2 + kGridPx, bh = kGridY * 2 + kGridPx;
    const uint64_t tag = view ? (isShow ? g.showArenaTag : g.battleArenaTag) : 0;
    if (!gBg.bmp || gBg.tag != tag || gBg.isShow != isShow || gBg.wallW != W || gBg.wallH != H) {
        std::vector<char> permWalls;
        if (view && view->hasWalls()) {
            const auto& wg = view->wallGrid();
            permWalls.assign(wg.size(), 0);
            bool any = false;
            for (int ty = 0; ty < H && ty < 40; ++ty)
                for (int tx = 0; tx < W && tx < 40; ++tx)
                    if (wg[ty * W + tx] && view->wallHp(tx, ty) == 0) { permWalls[ty * W + tx] = 1; any = true; }
            if (!any) permWalls.clear();
        }
        const int pbw = sc(bw), pbh = sc(bh);
        if (!gBg.bmp || (int)gBg.bmp->GetWidth() != pbw || (int)gBg.bmp->GetHeight() != pbh)
            gBg.bmp = std::make_unique<gp::Bitmap>(pbw, pbh, PixelFormat32bppPARGB);
        gp::Graphics bgr(gBg.bmp.get());
        bgr.ScaleTransform(g.dpiScale, g.dpiScale);
        drawArenaStatic(bgr, permWalls, W, H);
        gBg.tag = tag;
        gBg.isShow = isShow;
        gBg.wallW = W;
        gBg.wallH = H;
    }
    gr.SetInterpolationMode(gp::InterpolationModeNearestNeighbor);
    gr.DrawImage(gBg.bmp.get(), 0, 0, bw, bh); // scaled to match logical arena coords (1:1 physical pixels)
    if (!view) return;
    const Arena& a = *view;
    const float S_ = (float)kCell;
    auto cellX = [&](int tx) { return (float)(kGridX + tx * kCell); };
    auto cellY = [&](int ty) { return (float)(kGridY + ty * kCell); };
    auto inGrid = [](int tx, int ty) { return tx >= 0 && ty >= 0 && tx < 40 && ty < 40; };
    gr.SetSmoothingMode(gp::SmoothingModeNone);

    // Built walls, mines, turrets, tripwires, chargers, decoys (skip empty 40x40 grid scans).
    if (a.rules().buildCost > 0) {
        bool anyWallsUp = false, anyMinesUp = false, anyTrips = a.hasTripwires();
        for (const auto& rb : a.robots()) {
            anyWallsUp = anyWallsUp || rb.wallsUp > 0;
            anyMinesUp = anyMinesUp || rb.minesUp > 0;
        }
        if (anyWallsUp) {
            const int full = std::max(1, a.rules().wallHits);
            gp::Pen edge(gc(P_BUILT_EDGE), 1.5f);
            for (int ty = 0; ty < H && ty < 40; ++ty)
                for (int tx = 0; tx < W && tx < 40; ++tx) {
                    const int hp = a.wallHp(tx, ty);
                    if (hp <= 0) continue;
                    const float f = (float)hp / (float)full;
                    gp::SolidBrush fill(gp::Color(255, (BYTE)(150 - 50 * f), (BYTE)(105 - 40 * f), (BYTE)(60 - 25 * f)));
                    gr.FillRectangle(&fill, (INT)cellX(tx) + 1, (INT)cellY(ty) + 1, kCell - 2, kCell - 2);
                    gr.DrawRectangle(&edge, (INT)cellX(tx) + 2, (INT)cellY(ty) + 2, kCell - 4, kCell - 4);
                }
        }
        if (!a.events().wallHits.empty()) {
            gp::Pen flash(gc(0xffffff), 2);
            for (const auto& w : a.events().wallHits)
                gr.DrawRectangle(&flash, (INT)cellX(w.first) + 2, (INT)cellY(w.second) + 2, kCell - 4, kCell - 4);
        }

        // Mines (hidden from robots, shown here) as small diamonds in the owner's colour, ringed
        // after they click; turrets as dark squares with the owner's colour and a cross.
        if (anyMinesUp) {
            gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
            for (int ty = 0; ty < H && ty < 40; ++ty)
                for (int tx = 0; tx < W && tx < 40; ++tx) {
                    const int o = a.mineAt(tx, ty);
                    if (o < 0) continue;
                    const float cx = cellX(tx) + kCell / 2.0f, cy = cellY(ty) + kCell / 2.0f, r = kCell * 0.22f;
                    gp::PointF pts[4] = {{cx, cy - r}, {cx + r, cy}, {cx, cy + r}, {cx - r, cy}};
                    gp::SolidBrush mb(gc(P_BOT[o % 4], 0xaa));
                    gr.FillPolygon(&mb, pts, 4);
                }
            if (!a.events().clicks.empty()) {
                gp::Pen ring(gc(0xffffff), 1.5f);
                for (const auto& c : a.events().clicks)
                    gr.DrawEllipse(&ring, cellX(c.first) + 2.0f, cellY(c.second) + 2.0f, kCell - 4.0f, kCell - 4.0f);
            }
            gr.SetSmoothingMode(gp::SmoothingModeNone);
        }
        if (!a.turrets().empty()) {
            gp::SolidBrush base(gc(0x20242c));
            for (const auto& t : a.turrets()) {
                const INT x = (INT)cellX(t.x), y = (INT)cellY(t.y);
                gp::Pen tp(gc(P_BOT[t.owner % 4]), 2);
                gr.FillRectangle(&base, x + 2, y + 2, kCell - 4, kCell - 4);
                gr.DrawRectangle(&tp, x + 3, y + 3, kCell - 7, kCell - 7);
                gr.DrawLine(&tp, x + kCell / 2, y + 5, x + kCell / 2, y + kCell - 5);
                gr.DrawLine(&tp, x + 5, y + kCell / 2, x + kCell - 5, y + kCell / 2);
            }
        }
        // Tripwires (hidden from robots): a thin line in the owner's colour; white box when crossed.
        if (anyTrips) {
            for (int ty = 0; ty < H && ty < 40; ++ty)
                for (int tx = 0; tx < W && tx < 40; ++tx) {
                    const int o = a.tripAt(tx, ty);
                    if (o < 0) continue;
                    gp::Pen tw(gc(P_BOT[o % 4]), 1.5f);
                    gr.DrawLine(&tw, (INT)cellX(tx) + 3, (INT)cellY(ty) + kCell / 2, (INT)cellX(tx) + kCell - 3,
                                (INT)cellY(ty) + kCell / 2);
                }
        }
        // Portals used this tick: a ring at both ends in the robot's colour, joined by a dotted line.
        for (const auto& j : a.events().portals) {
            gp::Pen ring(gc(P_BOT[j.bot % 4]), 2);
            gr.DrawEllipse(&ring, (INT)cellX(j.fx) + 1, (INT)cellY(j.fy) + 1, kCell - 2, kCell - 2);
            gr.DrawEllipse(&ring, (INT)cellX(j.tx) + 1, (INT)cellY(j.ty) + 1, kCell - 2, kCell - 2);
            gp::Pen trail(gp::Color(150, (BYTE)((P_BOT[j.bot % 4] >> 16) & 255), (BYTE)((P_BOT[j.bot % 4] >> 8) & 255),
                                    (BYTE)(P_BOT[j.bot % 4] & 255)), 1.5f);
            trail.SetDashStyle(gp::DashStyleDot);
            gr.DrawLine(&trail, (INT)cellX(j.fx) + kCell / 2, (INT)cellY(j.fy) + kCell / 2,
                        (INT)cellX(j.tx) + kCell / 2, (INT)cellY(j.ty) + kCell / 2);
        }
        if (!a.events().tripped.empty()) {
            gp::Pen alert(gc(0xffffff), 2);
            for (const auto& t : a.events().tripped)
                gr.DrawRectangle(&alert, (INT)cellX(t.first) + 1, (INT)cellY(t.second) + 1, kCell - 2, kCell - 2);
        }
        // Snares (hidden from robots): X-web in owner's colour; violet box when triggered.
        if (a.hasSnares()) {
            for (int ty = 0; ty < H && ty < 40; ++ty)
                for (int tx = 0; tx < W && tx < 40; ++tx) {
                    const int o = a.snareAt(tx, ty);
                    if (o < 0) continue;
                    gp::Pen sp(gc(P_BOT[o % 4]), 1.5f);
                    const INT x = (INT)cellX(tx), y = (INT)cellY(ty);
                    gr.DrawLine(&sp, x + 3, y + 3, x + kCell - 3, y + kCell - 3);
                    gr.DrawLine(&sp, x + kCell - 3, y + 3, x + 3, y + kCell - 3);
                }
        }
        if (!a.events().snared.empty()) {
            gp::Pen sp(gc(0xc8a2ff), 2);
            for (const auto& t : a.events().snared)
                gr.DrawRectangle(&sp, (INT)cellX(t.first) + 1, (INT)cellY(t.second) + 1, kCell - 2, kCell - 2);
        }
        // Bombs: dark crimson circle edged in owner's colour (bright orange on final tick of fuse).
        if (!a.bombs().empty()) {
            gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
            gp::SolidBrush bFill(gc(0x401818));
            for (const auto& b : a.bombs()) {
                const int rem = std::max(0, a.rules().bombFuse - (a.tickCount() - b.placed));
                const float r = kCell * 0.32f, cx = cellX(b.x) + kCell / 2.0f, cy = cellY(b.y) + kCell / 2.0f;
                gp::Pen bp(gc(rem <= 1 ? 0xff9628 : P_BOT[b.owner % 4]), 2);
                gr.FillEllipse(&bFill, cx - r, cy - r, 2 * r, 2 * r);
                gr.DrawEllipse(&bp, cx - r, cy - r, 2 * r, 2 * r);
            }
            gr.SetSmoothingMode(gp::SmoothingModeNone);
        }
        // Harvesters: gold-filling square (out of startEnergy) edged in owner's colour.
        if (!a.harvesters().empty()) {
            const int full = std::max(1, a.rules().startEnergy);
            gp::SolidBrush hBase(gc(0x3a2e10)), hFill(gc(P_BATTERY));
            for (const auto& hv : a.harvesters()) {
                const INT x = (INT)cellX(hv.x), y = (INT)cellY(hv.y), side = kCell - 4;
                const INT fh = (INT)(side * std::min(1.0f, (float)hv.left / (float)full));
                gp::Pen hp(gc(P_BOT[hv.owner % 4]), 1.5f);
                gr.FillRectangle(&hBase, x + 2, y + 2, side, side);
                gr.FillRectangle(&hFill, x + 2, y + 2 + side - fh, side, fh);
                gr.DrawRectangle(&hp, x + 2, y + 2, side, side);
            }
        }
        // Chargers: dark green square filling with the energy left, edged in the owner's colour.
        if (!a.chargers().empty()) {
            const int full = std::max(1, a.rules().chargeAmount);
            gp::SolidBrush chBase(gc(0x123a24)), chFill(gc(0x4ee08a));
            for (const auto& c : a.chargers()) {
                const INT x = (INT)cellX(c.x), y = (INT)cellY(c.y), side = kCell - 6;
                const INT h = (INT)(side * std::min(1.0f, (float)c.left / (float)full));
                gp::Pen cp(gc(P_BOT[c.owner % 4]), 1.5f);
                gr.FillRectangle(&chBase, x + 3, y + 3, side, side);
                gr.FillRectangle(&chFill, x + 3, y + 3 + side - h, side, h);
                gr.DrawRectangle(&cp, x + 3, y + 3, side, side);
            }
            // Charger range: a faint square around each charger, clipped to the arena.
            gr.SetClip(gp::Rect(kGridX, kGridY, kGridPx, kGridPx));
            gp::Pen rangePen(gp::Color(90, 78, 224, 138), 1);
            const int cr2 = a.rules().chargeRange;
            for (const auto& c : a.chargers())
                gr.DrawRectangle(&rangePen, (INT)cellX(c.x - cr2), (INT)cellY(c.y - cr2), (2 * cr2 + 1) * kCell - 1,
                                 (2 * cr2 + 1) * kCell - 1);
            gr.ResetClip();
        }
        // Decoy clones: a dashed hollow robot in the builder's colour, with its facing.
        if (!a.clones().empty()) {
            gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
            for (const auto& d : a.clones()) {
                if (!d.alive) continue;
                gp::Pen dp(gc(P_BOT[d.owner % 4]), 2);
                dp.SetDashStyle(gp::DashStyleDash);
                const float r = kCell * 0.34f, cx = cellX(d.x) + kCell / 2.0f, cy = cellY(d.y) + kCell / 2.0f;
                gr.DrawEllipse(&dp, cx - r, cy - r, 2 * r, 2 * r);
                gp::Pen fp(gc(P_BOT[d.owner % 4]), 2);
                gr.DrawLine(&fp, cx, cy, cx + Arena::DX[d.dir] * kCell * 0.42f, cy + Arena::DY[d.dir] * kCell * 0.42f);
            }
            gr.SetSmoothingMode(gp::SmoothingModeNone);
        }
    }

    gp::SolidBrush batB(gc(P_BATTERY));
    for (const auto& b : a.batteryList())
        gr.FillRectangle(&batB, (INT)cellX(b.first) + 5, (INT)cellY(b.second) + 5, 7, 7);

    if (a.tickCount() > 0) {
        for (const auto& r : a.robots()) {
            if (!(r.alive || r.deathTick == a.tickCount())) continue;
            if (r.tx < 0 || !inGrid(r.tx, r.ty)) continue;
            bool atk = r.act.kind == ActKind::Attack;
            gp::SolidBrush tint(atk ? gp::Color(71, 255, 80, 80) : gc(P_BOT[r.id % 4], 0x33));
            gr.FillRectangle(&tint, (INT)cellX(r.tx), (INT)cellY(r.ty), kCell, kCell);
        }
    }

    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    for (const auto& r : a.robots()) {
        const uint32_t col = P_BOT[r.id % 4];
        const float x = cellX(r.x), y = cellY(r.y);
        if (!r.alive) {
            gp::Pen xp(gc(col, 115), 2);
            gr.DrawLine(&xp, x + 4, y + 4, x + S_ - 4, y + S_ - 4);
            gr.DrawLine(&xp, x + S_ - 4, y + 4, x + 4, y + S_ - 4);
            continue;
        }
        const float cx = x + S_ / 2, cy = y + S_ / 2, rad = S_ * 0.36f;
        gp::SolidBrush body(gc(col));
        gr.FillEllipse(&body, cx - rad, cy - rad, rad * 2, rad * 2);
        if (r.defending) {
            const float rr = S_ * 0.45f;
            gp::Pen ring(gc(0xffffff), 2);
            gr.DrawEllipse(&ring, cx - rr, cy - rr, rr * 2, rr * 2);
        }
        if (r.shieldTicks > 0) {
            const float rr = S_ * 0.48f;
            gp::Pen ring(gc(0x6ce5ff), 2);
            gr.DrawEllipse(&ring, cx - rr, cy - rr, rr * 2, rr * 2);
        }
        if (r.snared > 0) {
            gp::Pen sr(gc(0xc8a2ff), 1.5f);
            gr.DrawRectangle(&sr, x + 1.0f, y + 1.0f, S_ - 2.0f, S_ - 2.0f);
        }
        gp::Pen facing(gc(P_ARENA), 3);
        gr.DrawLine(&facing, cx, cy, cx + Arena::DX[r.dir] * S_ * 0.42f, cy + Arena::DY[r.dir] * S_ * 0.42f);
    }

    gr.SetSmoothingMode(gp::SmoothingModeNone);
    for (const auto& hit : a.events().hits) {
        gp::Pen fp(gc(hit.landed ? 0xffffff : P_BLOCKED), 3); // drawn where the target stood (it may be a clone that is gone)
        gr.DrawRectangle(&fp, (INT)cellX(hit.tx) + 2, (INT)cellY(hit.ty) + 2, kCell - 4, kCell - 4);
    }
    for (const auto& s : a.events().shots) { // turret shots: a line from the turret to the robot
        gp::Pen fp(gc(s.landed ? 0xffffff : P_BLOCKED), 2);
        gr.DrawLine(&fp, (INT)cellX(s.x) + kCell / 2, (INT)cellY(s.y) + kCell / 2, (INT)cellX(s.tx) + kCell / 2,
                    (INT)cellY(s.ty) + kCell / 2);
        gr.DrawRectangle(&fp, (INT)cellX(s.tx) + 2, (INT)cellY(s.ty) + 2, kCell - 4, kCell - 4);
    }
    { // smoke over everything on its tiles
        gp::SolidBrush haze(gp::Color(115, 170, 175, 185));
        for (const auto& c : a.clouds())
            for (int i = 0; i < c.n; ++i) gr.FillRectangle(&haze, (INT)cellX(c.x[i]), (INT)cellY(c.y[i]), kCell, kCell);
    }
    for (const auto& b : a.events().blasts) { // mines going off: orange, or pale blue when defended
        gp::SolidBrush fb(b.landed ? gp::Color(180, 255, 150, 40) : gp::Color(130, 127, 221, 255));
        gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        gr.FillEllipse(&fb, cellX(b.x) - kCell * 0.1f, cellY(b.y) - kCell * 0.1f, kCell * 1.2f, kCell * 1.2f);
        gr.SetSmoothingMode(gp::SmoothingModeNone);
    }
    if (!a.events().shockwaves.empty() || !a.events().bombBlasts.empty()) {
        gr.SetClip(gp::Rect(kGridX, kGridY, kGridPx, kGridPx));
        for (const auto& sw : a.events().shockwaves) {
            const uint32_t col = P_BOT[sw.bot % 4];
            gp::SolidBrush fill(gc(col, 42));
            gp::Pen edge(gc(col, 210), 2);
            const INT side = (2 * sw.range + 1) * kCell;
            gr.FillRectangle(&fill, (INT)cellX(sw.x - sw.range), (INT)cellY(sw.y - sw.range), side, side);
            gr.DrawRectangle(&edge, (INT)cellX(sw.x - sw.range) + 1, (INT)cellY(sw.y - sw.range) + 1, side - 2, side - 2);
        }
        for (const auto& bb : a.events().bombBlasts) {
            gp::SolidBrush fill(gp::Color(90, 255, 140, 40));
            gp::Pen edge(gc(0xff9628), 2);
            const INT side = (2 * bb.range + 1) * kCell;
            gr.FillRectangle(&fill, (INT)cellX(bb.x - bb.range), (INT)cellY(bb.y - bb.range), side, side);
            gr.DrawRectangle(&edge, (INT)cellX(bb.x - bb.range) + 1, (INT)cellY(bb.y - bb.range) + 1, side - 2, side - 2);
        }
        gr.ResetClip();
    }
    if (g.hoverTx >= 0 && g.hoverTy >= 0 && inGrid(g.hoverTx, g.hoverTy)) {
        gp::Pen hp(gp::Color(160, 230, 232, 236), 1.5f);
        gr.DrawRectangle(&hp, (INT)cellX(g.hoverTx) + 1, (INT)cellY(g.hoverTy) + 1, kCell - 2, kCell - 2);
    }
}

// Lock-free snapshot of Evolve state copied once per paint so GDI never holds E.mx.
struct EvoSnap {
    bool haveRun = false;
    bool running = false, stopReq = false;
    std::string dir;
    EvolveSettings settings;
    int nextGen = 0;
    bool hasChamp = false;
    int champId = 0, champParent = -1, champBorn = 0, champStmts = 0;
    Tier champOrigin = Tier::Clone;
    int takeovers = 0, tierWins[4] = {}, rejected = 0, prunes = 0, identical = 0;
    double lastBench = 0, lastOutsider = 0, gps = 0;
    bool hasLastBench = false, hasLastOutsider = false;
    int lastBenchGen = -1;
    bool hasBest = false;
    int bestId = -1, bestGen = -1;
    double bestHoldout = 0;
    std::vector<std::pair<int, double>> benchPts;
    std::vector<std::pair<int, double>> holdoutPts;
    std::vector<std::string> events;
};

EvoSnap captureEvoSnap() {
    EvoSnap s;
    s.running = E.running.load();
    s.stopReq = E.stopReq.load();
    std::lock_guard<std::mutex> lk(E.mx);
    s.haveRun = (bool)E.ev;
    s.dir = E.dir;
    s.settings = E.settings;
    s.nextGen = E.nextGen;
    s.hasChamp = E.hasChamp;
    if (E.hasChamp) {
        s.champId = E.champ.id;
        s.champParent = E.champ.parent;
        s.champBorn = E.champ.born;
        s.champOrigin = E.champ.origin;
        s.champStmts = countStatements(E.champ.ast);
    }
    s.takeovers = E.takeovers;
    for (int i = 0; i < 4; ++i) s.tierWins[i] = E.tierWins[i];
    s.rejected = E.rejected;
    s.prunes = E.prunes;
    s.identical = E.identical;
    s.lastBench = E.lastBench;
    s.hasLastBench = E.hasLastBench;
    s.lastBenchGen = E.lastBenchGen;
    s.lastOutsider = E.lastOutsider;
    s.hasLastOutsider = E.hasLastOutsider;
    s.gps = E.gps;
    s.hasBest = E.hasBest;
    s.bestId = E.bestId;
    s.bestGen = E.bestGen;
    s.bestHoldout = E.bestHoldout;
    s.benchPts = E.benchPts;
    s.holdoutPts = E.holdoutPts;
    s.events.assign(E.events.begin(), E.events.end());
    return s;
}

RECT chartPlot() { return {kPanelX + 44, kChartY + 30, kPanelR - 14, kChartY + kChartH - 26}; }

void chartRange(const EvoSnap& es, double& lo, double& hi, int& g0, int& g1) {
    lo = 1e9; hi = -1e9; g0 = INT_MAX; g1 = -1;
    auto scan = [&](const std::vector<std::pair<int, double>>& pts) {
        for (const auto& p : pts) {
            lo = std::min(lo, p.second);
            hi = std::max(hi, p.second);
            g0 = std::min(g0, p.first);
            g1 = std::max(g1, p.first);
        }
    };
    scan(es.benchPts);
    scan(es.holdoutPts);
    if (g1 < 0) { lo = 0; hi = 1; g0 = 0; g1 = 1; return; }
    double pad = std::max(0.25, (hi - lo) * 0.1);
    lo -= pad; hi += pad;
}

void drawSeries(gp::Graphics& gr, const std::vector<std::pair<int, double>>& series, uint32_t col,
                const RECT& p, double lo, double hi, int g0, int g1) {
    if (series.empty()) return;
    auto X = [&](int gen) {
        return g1 == g0 ? (float)(p.left + p.right) / 2
                        : p.left + (float)(gen - g0) / (float)(g1 - g0) * (float)(p.right - p.left);
    };
    auto Y = [&](double v) { return p.bottom - (float)((v - lo) / (hi - lo)) * (float)(p.bottom - p.top); };
    gp::Pen line(gc(col), 2);
    const size_t n = series.size(), stride = std::max<size_t>(1, n / 300);
    std::vector<gp::PointF> pts;
    pts.reserve(std::min<size_t>(n, 302));
    for (size_t i = 0; i < n; i += stride) pts.emplace_back(X(series[i].first), Y(series[i].second));
    if ((n - 1) % stride) pts.emplace_back(X(series.back().first), Y(series.back().second));
    if (pts.size() >= 2) gr.DrawLines(&line, pts.data(), (INT)pts.size());
    gp::SolidBrush dot(gc(col));
    gr.FillEllipse(&dot, pts.back().X - 3.0f, pts.back().Y - 3.0f, 6.0f, 6.0f);
}

void drawChart(gp::Graphics& gr, const EvoSnap& es, double lo, double hi, int g0, int g1) {
    const RECT p = chartPlot();
    gr.SetSmoothingMode(gp::SmoothingModeNone);
    gp::Pen axis(gc(P_GRID), 1);
    for (int i = 0; i <= 2; ++i) {
        int y = p.top + (p.bottom - p.top) * i / 2;
        gr.DrawLine(&axis, (INT)p.left, y, (INT)p.right, y);
    }
    if (es.benchPts.empty() && es.holdoutPts.empty()) return;
    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    drawSeries(gr, es.benchPts, P_BATTERY, p, lo, hi, g0, g1);
    drawSeries(gr, es.holdoutPts, P_HOLDOUT, p, lo, hi, g0, g1);
    if (es.hasBest && es.bestGen >= g0 && es.bestGen <= g1) {
        const float bx = g1 == g0 ? (float)(p.left + p.right) / 2
                                  : p.left + (float)(es.bestGen - g0) / (float)(g1 - g0) * (float)(p.right - p.left);
        const float by = p.bottom - (float)((es.bestHoldout - lo) / (hi - lo)) * (float)(p.bottom - p.top);
        gp::PointF dia[4] = {{bx, by - 5.0f}, {bx + 5.0f, by}, {bx, by + 5.0f}, {bx - 5.0f, by}};
        gp::Pen ring(gc(0xffffff), 1.5f);
        gr.DrawPolygon(&ring, dia, 4);
    }
}

void drawShapes(gp::Graphics& gr, bool paintArena, bool paintPanel, const EvoSnap& es, const CodeView& cv) {
    gr.SetSmoothingMode(gp::SmoothingModeNone);
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    gp::SolidBrush bg(gc(P_BG));
    if (paintPanel && g.panelStripOnly) { // only the showcase strip under the Evolve panel
        if (paintArena) gr.FillRectangle(&bg, 0, 0, kPanelX - 4, kClientH);
        gr.FillRectangle(&bg, kPanelX - 4, kShowY - 2, kClientW - (kPanelX - 4), kClientH - (kShowY - 2));
    } else if (paintArena && paintPanel) gr.FillRectangle(&bg, 0, 0, kClientW, kClientH);
    else if (paintArena) gr.FillRectangle(&bg, 0, 0, kPanelX - 4, kClientH);
    else if (paintPanel) gr.FillRectangle(&bg, kPanelX - 4, 0, kClientW - (kPanelX - 4), kClientH);

    if (paintArena) {
        const bool show = showcaseTab(g.tab);
        drawArena(gr, show ? S.arena.get() : g.arena.get(), show);
    }
    if (!paintPanel) return;

    prepGraphics(gr);
    for (const auto& b : g.boxes) {
        if (b.tab != g.tab) continue;
        if (g.panelStripOnly && b.rc.bottom < kShowY - 2) continue;
        if (b.tab == TAB_SCORING && b.subTab >= 0 && b.subTab != g.scoringSubTab) continue;
        fillRound(gr, P_BTN, (float)b.rc.left, (float)b.rc.top, (float)(b.rc.right - b.rc.left),
                  (float)(b.rc.bottom - b.rc.top), 6);
    }

    if (g.tab == TAB_BATTLE) {
        for (int i = 0; i < 4; ++i) {
            RECT c = cardRect(i);
            fillRound(gr, P_CARD, (float)c.left, (float)c.top, kPanelW, kCardH, 6);
            fillRound(gr, P_BTN, c.left + 10.0f, c.top + 38.0f, kPanelW - 20.0f, 6, 3);
            if (g.arena) {
                const Robot& r = g.arena->robots()[i];
                float fw = (kPanelW - 20.0f) * (float)r.energy / (float)std::max(1, g.arena->rules().maxEnergy);
                if (fw > 0.5f) fillRound(gr, P_BOT[i], c.left + 10.0f, c.top + 38.0f, fw, 6, 3);
            }
        }
        // Interactive timeline scrubber bar
        fillRound(gr, P_BTN, (float)kPanelX, (float)(kScrubY + 4), (float)kPanelW, 6.0f, 3.0f);
        if (g.arena && g.battleMaxTick > 0) {
            const float frac = std::min(1.0f, (float)g.arena->tickCount() / (float)g.battleMaxTick);
            const float fw = kPanelW * frac;
            if (fw > 1.0f) fillRound(gr, 0x5aa2ff, (float)kPanelX, (float)(kScrubY + 4), fw, 6.0f, 3.0f);
            gp::SolidBrush thumb(gc(P_TEXT));
            gr.FillEllipse(&thumb, kPanelX + fw - 5.5f, kScrubY + 1.5f, 11.0f, 11.0f);
        }
    } else if (g.tab == TAB_CODE) {
        const float top = kCodeY, h = (float)(kClientH - 12 - kCodeY);
        fillRound(gr, P_CARD, kPanelX, top, kPanelW, h, 6);
        if (cv.have) {
            gr.SetSmoothingMode(gp::SmoothingModeNone);
            gp::SolidBrush addB(gp::Color(40, 78, 224, 138)); // green tint on new lines
            const int vis = codeVisibleLines();
            for (int i = 0; i < vis && g.codeScroll + i < (int)cv.lines.size(); ++i)
                if ((size_t)(g.codeScroll + i) < cv.added.size() && cv.added[g.codeScroll + i])
                    gr.FillRectangle(&addB, kPanelX + 4, kCodeY + 8 + i * kCodeLineH, kPanelW - 16, kCodeLineH);
            if ((int)cv.lines.size() > vis) { // interactive scrollbar
                prepGraphics(gr);
                const float trackY = top + 8, trackH = h - 16;
                const float thumbH = std::max(24.0f, trackH * vis / (float)cv.lines.size());
                const float thumbY = trackY + (trackH - thumbH) * g.codeScroll /
                                                  (float)std::max(1, (int)cv.lines.size() - vis);
                fillRound(gr, P_BTN, kPanelR - 9.0f, trackY, 6, trackH, 3);
                fillRound(gr, P_MUTED, kPanelR - 9.0f, thumbY, 6, thumbH, 3, g.codeDragging ? 220 : 150);
            }
        }
    } else if (g.tab == TAB_EVOLVE) {
      if (!g.panelStripOnly) {
        fillRound(gr, P_CARD, kPanelX, kStatsY, kPanelW, kStatsH, 6);
        fillRound(gr, P_CARD, kPanelX, kChartY, kPanelW, kChartH, 6);
        fillRound(gr, P_CARD, kPanelX, kEventsY, kPanelW, kEventsH, 6);
        double lo, hi;
        int g0, g1;
        chartRange(es, lo, hi, g0, g1);
        drawChart(gr, es, lo, hi, g0, g1);
        // Mini scrollbar on Recent Events if scrollable
        if (es.events.size() > 4) {
            const float trackY = kEventsY + 26.0f, trackH = kEventsH - 32.0f;
            const int maxScr = (int)es.events.size() - 4;
            const int scr = std::max(0, std::min(g.eventsScroll, maxScr));
            const float thumbH = std::max(14.0f, trackH * 4.0f / (float)es.events.size());
            const float frac = maxScr > 0 ? 1.0f - (float)scr / (float)maxScr : 1.0f;
            fillRound(gr, P_BTN, kPanelR - 8.0f, trackY, 4, trackH, 2);
            fillRound(gr, P_MUTED, kPanelR - 8.0f, trackY + (trackH - thumbH) * frac, 4, thumbH, 2, 130);
        }
      }
        if (S.arena) { // showcase energy meters
            for (int i = 0; i < 4; ++i) {
                const Robot& r = S.arena->robots()[i];
                float x = kPanelX + (i % 2) * (kPanelW / 2.0f), y = kShowY + 24.0f + (i / 2) * 36.0f + 20;
                float full = kPanelW / 2.0f - 16;
                fillRound(gr, P_BTN, x, y, full, 5, 2.5f);
                float fw = full * (float)r.energy / (float)std::max(1, S.arena->rules().maxEnergy);
                if (fw > 0.5f) fillRound(gr, P_BOT[i], x, y, fw, 5, 2.5f);
            }
        }
    }
}

void drawText(HDC hdc, const EvoSnap& es, const CodeView& cv) {
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(hdc, g.fontUi);
    auto put = [&](HFONT f, uint32_t col, RECT rc, const std::string& s, UINT fmt) {
        SelectObject(hdc, f);
        SetTextColor(hdc, cr(col));
        RECT sr = {sc(rc.left), sc(rc.top), sc(rc.right), sc(rc.bottom)};
        DrawTextA(hdc, s.c_str(), -1, &sr, fmt | DT_NOPREFIX);
    };
    const UINT line = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;

    if (g.tab == TAB_BATTLE) {
        std::string title;
        for (int i = 0; i < 4; ++i) title += (i ? " vs " : "") + g.slots[i].name;
        title += "  (seed " + std::to_string(g.seed) + (g.arena && g.arena->hasWalls() ? ", maze" : "") + ")";
        put(g.fontBold, P_TEXT, {kPanelX, 50, kPanelR, 74}, title, line);
        put(g.fontUi, P_MUTED, {kPanelX, kBRowSeed, kPanelX + 40, kBRowSeed + kRowH}, "Seed", line);
        put(g.fontUi, P_MUTED, {kPanelX, kBRowSpeed, kSpeedX - 6, kBRowSpeed + kRowH}, "Speed", line);
        if (g.arena) {
            const Arena& a = *g.arena;
            const auto rk = a.ranks();
            const auto pts = scoreBattle(a, g.settings.weights, rk);
            for (int i = 0; i < 4; ++i) {
                const Robot& r = a.robots()[i];
                const RECT c = cardRect(i);
                const float op = r.alive ? 1.0f : 0.45f;
                const uint32_t nameCol = fade(P_BOT[i], P_CARD, op), mutedCol = fade(P_MUTED, P_CARD, op);
                const int loadLeft = c.right - 10 - kLoadW - 3 - kPickW;
                std::string name = std::to_string(i + 1) + " " + g.slots[i].name;
                SelectObject(hdc, g.fontBold);
                SIZE sz = {};
                GetTextExtentPoint32A(hdc, name.c_str(), (int)name.size(), &sz);
                int nameRight = std::min((int)c.left + 10 + unsc((int)sz.cx), loadLeft - 72);
                put(g.fontBold, nameCol, {c.left + 10, c.top + 8, nameRight, c.top + 30}, name, line);
                std::string status;
                if (a.over()) status = "place " + std::to_string(rk[i]) + ", " + fmtNum(pts[i], 1) + " pts";
                else if (!r.alive) status = "destroyed";
                else {
                    status = "E " + std::to_string(r.energy);
                    int k = (int)r.act.kind;
                    if (a.tickCount() > 0) {
                        status += std::string("  ") + kActNames[k];
                        bool canFail = k == (int)ActKind::Move || k == (int)ActKind::Attack || k == (int)ActKind::Refuel ||
                                       k == (int)ActKind::Build;
                        if (canFail && !r.ok) status += " (failed)";
                    }
                }
                put(g.fontSmall, a.over() ? P_TEXT : mutedCol, {nameRight + 6, c.top + 8, loadLeft - 4, c.top + 30},
                    status, line);
                char l1[128], l2[128];
                std::snprintf(l1, sizeof l1, "Pos (%d,%d) %s   Kills %d   Dmg %d   Pts %.1f", r.x, r.y, kDirNames[r.dir],
                              r.kills, r.damageDealt, pts[i]);
                if (a.rules().buildCost > 0) {
                    std::snprintf(l2, sizeof l2, "Ref %d  Hits %d  Str %d  W %d/%d  M %d  T %d  P %d", r.refuels,
                                  r.damageTaken / std::max(1, a.rules().attackDamage), r.strikes, r.wallsUp,
                                  r.wallsBuilt, r.minesUp, r.turretUp, r.portals);
                } else {
                    std::snprintf(l2, sizeof l2, "Refuels %d     Hits taken %d     Strikes %d", r.refuels,
                                  r.damageTaken / std::max(1, a.rules().attackDamage), r.strikes);
                }
                put(g.fontSmall, mutedCol, {c.left + 10, c.top + 52, c.right - 10, c.top + 70}, l1, line);
                put(g.fontSmall, mutedCol, {c.left + 10, c.top + 72, c.right - 10, c.top + 90}, l2, line);
            }
            std::string tickTxt = "tick " + std::to_string(a.tickCount()) +
                                  (g.battleMaxTick > a.tickCount() ? " / " + std::to_string(g.battleMaxTick) : "") +
                                  (a.over() ? "   finished" : "   " + std::to_string(a.batteryCount()) + " batteries");
            put(g.fontSmall, P_TEXT, {kPanelX, kScrubY + 18, kPanelR, kScrubY + 36}, tickTxt, line);
            std::string slotNames[4] = {g.slots[0].name, g.slots[1].name, g.slots[2].name, g.slots[3].name};
            const std::string hover = describeHoverTile(g.arena.get(), slotNames);
            if (!hover.empty()) {
                put(g.fontSmall, P_SENSE, {kPanelX, kScrubY + 38, kPanelR, kClientH - 4}, "Tile " + hover, DT_WORDBREAK);
            } else {
                put(g.fontSmall, P_MUTED, {kPanelX, kScrubY + 38, kPanelR, kClientH - 4},
                    "Hover arena to inspect tiles. Drag bar to scrub. Drop .gb files on cards. Space=Play, ,/.=Step, R=Reset.",
                    DT_WORDBREAK);
            }
        }
    } else if (g.tab == TAB_EVOLVE) {
      if (!g.panelStripOnly) { // a showcase frame repaints only the legend below
        std::string title = es.haveRun ? "Run: " + fs::path(es.dir).filename().string() + "  (seed " +
                                             std::to_string(es.settings.seed) +
                                             (es.settings.rules.map == MAP_MAZE
                                                  ? (es.settings.rules.mapSeed ? ", fixed maze" : ", mazes")
                                                  : "") + ")"
                                       : "No run loaded";
        put(g.fontBold, P_TEXT, {kPanelX, 50, kPanelR, 74}, title, line);
        put(g.fontUi, P_MUTED, {kPanelX, kERow2, kPanelX + 38, kERow2 + kRowH}, "Seed", line);
        put(g.fontUi, P_MUTED, {kPanelX + 224, kERow2, kPanelX + 280, kERow2 + kRowH}, "Threads", line);
        put(g.fontUi, P_MUTED, {kPanelX, kBRowSpeed, kSpeedX - 6, kBRowSpeed + kRowH}, "Speed", line);

        // stats
        const int x = kPanelX + 12, r = kPanelR - 12;
        int y = kStatsY + 8;
        auto stat = [&](const std::string& s, uint32_t col = P_MUTED) {
            put(g.fontSmall, col, {x, y, r, y + 18}, s, line);
            y += 19;
        };
        std::string status = es.running ? (es.stopReq ? "stopping after this generation..." : "running") : "stopped";
        stat("Generation " + std::to_string(es.nextGen) + "   " + status +
                 (es.running ? "   " + fmtNum(es.gps, 1) + " gen/s" : ""),
             P_TEXT);
        if (es.hasChamp) {
            std::string born = es.champParent < 0 ? "starting script"
                               : es.champOrigin == Tier::Prune
                                   ? "pruned from #" + std::to_string(es.champParent) + ", gen " + std::to_string(es.champBorn)
                                   : std::string(tierName(es.champOrigin)) + " of #" + std::to_string(es.champParent) +
                                         ", gen " + std::to_string(es.champBorn);
            stat("Champion #" + std::to_string(es.champId) + " (" + born + "), " + std::to_string(es.champStmts) + " stmts");
        } else stat("Champion: none yet");
        stat("Takeovers " + std::to_string(es.takeovers) + ":  micro " + std::to_string(es.tierWins[1]) + ",  local " +
             std::to_string(es.tierWins[2]) + ",  macro " + std::to_string(es.tierWins[3]) + "   rej " +
             std::to_string(es.rejected) + ",  prunes " + std::to_string(es.prunes) + ",  ident " +
             std::to_string(es.identical));
        std::string scores = es.hasLastBench ? "Bench " + fmtNum(es.lastBench) + " (g" + std::to_string(es.lastBenchGen) + ")"
                                             : "Bench: --";
        if (es.hasLastOutsider) scores += "   Out " + fmtNum(es.lastOutsider);
        if (es.hasBest) scores += "   Best " + fmtNum(es.bestHoldout) + " (#" + std::to_string(es.bestId) + ")";
        stat(scores, es.hasBest ? P_HOLDOUT : P_MUTED);
        stat(es.haveRun ? "Folder: " + es.dir : "Use New run, Resume run, or just press Auto-run.");

        // chart labels
        put(g.fontSmall, P_TEXT, {kPanelX + 12, kChartY + 6, kPanelR - 12, kChartY + 24},
            "Benchmark (gold) & Held-out (green)  pts/round", line);
        const RECT p = chartPlot();
        double lo, hi;
        int g0, g1;
        chartRange(es, lo, hi, g0, g1);
        if (es.benchPts.empty() && es.holdoutPts.empty()) {
            int every = es.haveRun ? es.settings.benchEvery : g.settings.benchEvery;
            put(g.fontSmall, P_MUTED, p, every > 0 ? "measured every " + std::to_string(every) + " generations"
                                                   : "benchmark & holdout are off (Scoring tab)",
                line | DT_CENTER);
        } else {
            put(g.fontSmall, P_MUTED, {kPanelX + 4, p.top - 9, p.left - 4, p.top + 9}, fmtNum(hi, 1), line | DT_RIGHT);
            put(g.fontSmall, P_MUTED, {kPanelX + 4, p.bottom - 9, p.left - 4, p.bottom + 9}, fmtNum(lo, 1),
                line | DT_RIGHT);
            put(g.fontSmall, P_MUTED, {p.left, p.bottom + 4, p.left + 120, p.bottom + 22}, "gen " + std::to_string(g0), line);
            put(g.fontSmall, P_MUTED, {p.right - 120, p.bottom + 4, p.right, p.bottom + 22}, "gen " + std::to_string(g1),
                line | DT_RIGHT);
        }

        // scrollable events
        std::string evHead = "Recent events";
        if (es.events.size() > 4) evHead += " (scroll for " + std::to_string(es.events.size()) + ")";
        put(g.fontSmall, P_TEXT, {kPanelX + 12, kEventsY + 6, kPanelR - 12, kEventsY + 24}, evHead, line);
        int ey = kEventsY + 26;
        const int totalEv = (int)es.events.size();
        const int maxScr = std::max(0, totalEv - 4);
        const int scr = std::max(0, std::min(g.eventsScroll, maxScr));
        const int endIdx = totalEv - scr;
        const int startIdx = std::max(0, endIdx - 4);
        for (int i = startIdx; i < endIdx; ++i) {
            put(g.fontSmall, P_MUTED, {kPanelX + 12, ey, kPanelR - 14, ey + 18}, es.events[i], line);
            ey += 18;
        }

      }
        // showcase legend
        if (S.arena) {
            std::string showNames[4] = {S.names[0], S.names[1], S.names[2], S.names[3]};
            const std::string hover = describeHoverTile(S.arena.get(), showNames);
            std::string st = !hover.empty()
                                 ? "Tile " + hover
                                 : "Showcase: gen " + std::to_string(S.gen) + ", rd " + std::to_string(S.round + 1) +
                                       ", tick " + std::to_string(S.arena->tickCount()) +
                                       (g.showcasePaused ? " (paused)" : S.arena->over() ? ", finished" : "");
            put(g.fontSmall, !hover.empty() ? P_SENSE : P_TEXT, {kPanelX, kShowY, kPanelR - 86, kShowY + 20}, st, line);
            const auto rk = S.arena->ranks();
            for (int i = 0; i < 4; ++i) {
                const Robot& rb = S.arena->robots()[i];
                int lx = kPanelX + (i % 2) * (kPanelW / 2), ly = kShowY + 24 + (i / 2) * 36;
                std::string s = S.names[i] + "  " +
                                (S.arena->over() ? "place " + std::to_string(rk[i])
                                                 : rb.alive ? "E " + std::to_string(rb.energy) : "destroyed");
                put(g.fontSmall, fade(P_BOT[i], P_BG, rb.alive || S.arena->over() ? 1.0f : 0.45f),
                    {lx, ly, lx + kPanelW / 2 - 16, ly + 20}, s, line);
            }
        } else {
            put(g.fontSmall, P_MUTED, {kPanelX, kShowY, kPanelR - 86, kShowY + 40},
                "Battles from the newest generation play in the arena while evolution runs.", DT_WORDBREAK);
        }
    } else if (g.tab == TAB_CODE) {
        if (!cv.have) {
            put(g.fontBold, P_TEXT, {kPanelX, 50, kPanelR, 74},
                g.codeSource == 1 ? "No best held-out champion yet" : "No champion yet", line);
            put(g.fontSmall, P_MUTED, {kPanelX, kCodeHeadY, kPanelR, kCodeY - 4},
                "Start or resume a run on the Evolve tab, or use Src to inspect Battle slots 1-4.",
                DT_WORDBREAK);
        } else {
            const ChampEntry& c = cv.cur;
            if (!cv.isChamp) {
                put(g.fontBold, P_TEXT, {kPanelX, 50, kPanelR, 74}, cv.titleOverride, line);
                put(g.fontSmall, P_TEXT, {kPanelX, kCodeHeadY, kPanelR, kCodeHeadY + 18}, cv.subOverride, line);
                put(g.fontSmall, P_MUTED, {kPanelX, kCodeHeadY + 20, kPanelR, kCodeHeadY + 38},
                    std::to_string(cv.lines.size()) + " lines   (Ctrl+C copies to clipboard)", line);
                if (!c.edits.empty() && c.edits != "ancestor")
                    put(g.fontSmall, P_MUTED, {kPanelX, kCodeHeadY + 40, kPanelR, kCodeY - 4},
                        "Edits: " + c.edits, DT_WORDBREAK | DT_END_ELLIPSIS);
            } else {
                std::string origin = c.parent < 0 ? "starting script"
                                                  : c.tier + " child of #" + std::to_string(c.parent);
                put(g.fontBold, P_TEXT, {kPanelX, 50, kPanelR, 74},
                    "Champion #" + std::to_string(c.id) + "   (" + origin + ")", line);
                std::string pos = cv.total == 0 ? "current champion"
                                  : "champion " + std::to_string(cv.index + 1) + " of " + std::to_string(cv.total) +
                                        ", took over in generation " + std::to_string(c.gen) +
                                        (g.codeIndex < 0 ? ", following latest" : "");
                put(g.fontSmall, P_TEXT, {kPanelX, kCodeHeadY, kPanelR, kCodeHeadY + 18}, pos, line);
                std::string change = cv.prevId < 0 ? "first champion of this run"
                                     : "+" + std::to_string(cv.addedCount) + " / -" + std::to_string(cv.removedCount) +
                                           " lines vs #" + std::to_string(cv.prevId) + " (new lines highlighted)";
                put(g.fontSmall, cv.prevId < 0 ? P_MUTED : 0x4ee08a, {kPanelX, kCodeHeadY + 20, kPanelR, kCodeHeadY + 38},
                    change, line);
                put(g.fontSmall, P_MUTED, {kPanelX, kCodeHeadY + 40, kPanelR, kCodeY - 4},
                    c.edits.empty() || c.edits == "ancestor" ? "" : "Edits: " + c.edits, DT_WORDBREAK | DT_END_ELLIPSIS);
            }

            // Cached tokenized code lines (fast, coalesced runs, # comments & senses colored)
            SelectObject(hdc, g.fontMono);
            const int vis = codeVisibleLines();
            const int right = sc(kPanelR - 14);
            SIZE dotsSz = {};
            GetTextExtentPoint32A(hdc, "...", 3, &dotsSz);
            for (int i = 0; i < vis && g.codeScroll + i < (int)cv.lines.size(); ++i) {
                const int ln = g.codeScroll + i;
                const int y = sc(kCodeY + 8 + i * kCodeLineH);
                const bool isNew = (size_t)ln < cv.added.size() && cv.added[ln] != 0;
                SetTextColor(hdc, cr(isNew ? 0x4ee08a : fade(P_MUTED, P_CARD, 0.6f)));
                std::string num = (isNew ? "+" : " ") + std::to_string(ln + 1);
                RECT gr2 = {sc(kPanelX + 4), y, sc(kPanelX + kCodeGutter - 8), y + sc(kCodeLineH)};
                DrawTextA(hdc, num.c_str(), -1, &gr2, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

                int x = sc(kPanelX + kCodeGutter);
                if ((size_t)ln >= gTokCache.lines.size()) continue;
                const auto& runs = gTokCache.lines[ln];
                for (size_t ri = 0; ri < runs.size() && x < right; ++ri) {
                    const auto& run = runs[ri];
                    SIZE sz = {};
                    GetTextExtentPoint32A(hdc, run.text.c_str(), (int)run.text.size(), &sz);
                    const bool more = ri + 1 < runs.size();
                    if (x + sz.cx + (more ? dotsSz.cx : 0) > right) {
                        // Fit as many chars of this run as possible before "..."
                        int avail = right - x - dotsSz.cx;
                        int fit = 0;
                        if (avail > 0) {
                            while (fit < (int)run.text.size()) {
                                SIZE subSz = {};
                                GetTextExtentPoint32A(hdc, run.text.c_str(), fit + 1, &subSz);
                                if (subSz.cx > avail) break;
                                ++fit;
                            }
                            if (fit > 0) {
                                SetTextColor(hdc, cr(run.col));
                                TextOutA(hdc, x, y, run.text.c_str(), fit);
                                SIZE subSz = {};
                                GetTextExtentPoint32A(hdc, run.text.c_str(), fit, &subSz);
                                x += subSz.cx;
                            }
                        }
                        if (x + dotsSz.cx <= right) {
                            SetTextColor(hdc, cr(P_MUTED));
                            TextOutA(hdc, x, y, "...", 3);
                        }
                        break;
                    }
                    SetTextColor(hdc, cr(run.col));
                    TextOutA(hdc, x, y, run.text.c_str(), (int)run.text.size());
                    x += sz.cx;
                }
            }
        }
    } else { // scoring
        put(g.fontBold, P_TEXT, {kPanelX, 46, kPanelR, 70}, "Scoring, selection and arena rules", line);
        for (auto& sec : kSections) {
            if (sec.subTab != g.scoringSubTab) continue;
            int y = sectionY(sec.row);
            put(g.fontSmall, P_TEXT, {kPanelX, y, kPanelR, y + 20}, sec.title, line);
        }
        for (auto& f : kFields) {
            if (f.subTab != g.scoringSubTab) continue;
            put(g.fontSmall, P_MUTED, fieldLabelRect(f), f.label, line);
        }
        put(g.fontSmall, P_MUTED, {kPanelX, kSBuildY, kPanelX + 48, kSBuildY + kSRowH}, "Builds", line);
        put(g.fontSmall, g.scoringDirty ? P_BATTERY : P_TEXT, {kPanelX, kSButtonsY + 33, kPanelR, kSButtonsY + 49},
            g.scoringStatus, line);
        put(g.fontSmall, P_MUTED, {kPanelX, kSButtonsY + 49, kPanelR, kSButtonsY + 65},
            "0 turns a feature off. Map seed 0 = new maze/battle. Ctrl+Browse adds bots (up to 3).", line);
    }
    SelectObject(hdc, oldFont);
}

bool isActiveButton(int id) {
    if (id >= ID_TAB_0 && id <= ID_TAB_LAST) return id - ID_TAB_0 == g.tab;
    if (id >= ID_BTN_SPEED_0 && id <= ID_BTN_SPEED_4) return id - ID_BTN_SPEED_0 == g.speedIdx;
    if (id == ID_CODE_LATEST) return g.codeSource == 0 && g.codeIndex < 0;
    if (id >= ID_SC_SUB_0 && id <= ID_SC_SUB_2) return id - ID_SC_SUB_0 == g.scoringSubTab;
    return false;
}

void drawButton(const DRAWITEMSTRUCT* di) {
    const int id = (int)di->CtlID;
    const RECT rc = di->rcItem;
    const bool disabled = (di->itemState & ODS_DISABLED) != 0;
    const bool pressed = !disabled && (di->itemState & ODS_SELECTED) != 0;
    const bool hovered = !disabled && g.hoverBtn == di->hwndItem;
    const bool toggle = (id >= ID_TAB_0 && id <= ID_TAB_LAST) || (id >= ID_BTN_SPEED_0 && id <= ID_BTN_SPEED_4) ||
                        id == ID_CODE_LATEST || (id >= ID_SC_SUB_0 && id <= ID_SC_SUB_2);
    const bool active = isActiveButton(id);
    const bool onCard = (id >= ID_BTN_LOAD_0 && id <= ID_BTN_LOAD_3) || (id >= ID_BTN_PICK_0 && id <= ID_BTN_PICK_3);
    const bool go = (id == ID_EV_AUTO && E.running) || (id == ID_SC_APPLY && g.scoringDirty);
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    uint32_t fill = disabled ? P_CARD : go ? P_GO : (pressed || active) ? P_BTN_HI : hovered ? P_BTN_HOVER : P_BTN;
    {
        gp::Graphics gr(di->hDC);
        gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::SolidBrush back(gc(onCard ? P_CARD : P_BG));
        gr.FillRectangle(&back, (INT)rc.left, (INT)rc.top, w, h);
        prepGraphics(gr);
        fillRound(gr, fill, (float)rc.left, (float)rc.top, (float)w, (float)h, 6.0f * g.dpiScale);
    }
    std::string text = getText(di->hwndItem);
    if (id == ID_EV_AUTO) text = E.running ? (E.stopReq ? "Stopping..." : "Stop") : "Auto-run";
    if (id == ID_EV_SHOW_PAUSE) text = g.showcasePaused ? "Resume show" : "Pause show";
    if (id == ID_BTN_MAP)
        text = g.settings.rules.map == MAP_MAZE
                   ? (g.settings.rules.mapSeed ? "Map: fixed maze" : "Map: maze (seed)")
                   : "Map: open";
    if (id == ID_EV_FROM)
        text = "Start: " + (g.startMode == 1 ? std::string("all 4 battle bots")
                            : g.startMode == 2 ? fileStem(g.startFile) + ".gb" : g.slots[0].name);
    if (id == ID_CODE_SOURCE) {
        if (g.codeSource == 0) text = "Src: Champ v";
        else if (g.codeSource == 1) text = "Src: Best v";
        else text = "Src: Slot" + std::to_string(g.codeSource - 1) + " v";
    }
    if (id == ID_SC_BUILDS) text = buildsButtonText(g.allowedEdit);
    SetBkMode(di->hDC, TRANSPARENT);
    uint32_t txtCol = disabled ? fade(P_MUTED, P_CARD, 0.45f)
                      : (id == ID_SC_BUILDS && (g.allowedEdit & kAllBuildsMask) == 0) ? P_MUTED
                      : toggle && !active ? P_MUTED : P_TEXT;
    SetTextColor(di->hDC, cr(txtCol));
    const bool smallBtn = onCard || id == ID_SC_BUILDS || id == ID_EV_SHOW_PAUSE ||
                          (id >= ID_SC_SUB_0 && id <= ID_SC_SUB_2) ||
                          id == ID_SC_PRESETS || id == ID_CODE_SOURCE || id == ID_EV_FOLDER;
    HGDIOBJ of = SelectObject(di->hDC, smallBtn ? g.fontSmall : g.fontUi);
    if (id == ID_SC_BUILDS) {
        RECT tr = rc;
        tr.left += sc(10);
        tr.right -= sc(22);
        DrawTextA(di->hDC, text.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        RECT ar = rc;
        ar.right -= sc(9);
        SetTextColor(di->hDC, cr(P_MUTED));
        DrawTextA(di->hDC, "v", -1, &ar, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else {
        RECT tr = rc;
        DrawTextA(di->hDC, text.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    SelectObject(di->hDC, of);
}

void useDarkTitleBar(HWND hwnd) {
    using SetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE m = LoadLibraryA("dwmapi.dll")) {
        auto fn = reinterpret_cast<SetAttr>(reinterpret_cast<void*>(GetProcAddress(m, "DwmSetWindowAttribute")));
        BOOL on = TRUE;
        if (fn && FAILED(fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &on, sizeof on)))
            fn(hwnd, 19 /* Win10 1903 fallback */, &on, sizeof on);
        FreeLibrary(m);
    }
}

WNDPROC gOrigBtnProc = nullptr;
LRESULT CALLBACK btnSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEMOVE) {
        if (g.hoverBtn != hwnd) {
            HWND prev = g.hoverBtn;
            g.hoverBtn = hwnd;
            if (prev) InvalidateRect(prev, nullptr, FALSE);
            InvalidateRect(hwnd, nullptr, FALSE);
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
        }
    } else if (msg == WM_MOUSELEAVE) {
        if (g.hoverBtn == hwnd) {
            g.hoverBtn = nullptr;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    return CallWindowProcA(gOrigBtnProc, hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- window
HWND makeBtn(HWND parent, const char* text, int x, int y, int w, int h, int id, int tab, int subTab = -1) {
    HWND b = CreateWindowA("BUTTON", text, WS_CHILD | BS_OWNERDRAW, sc(x), sc(y), sc(w), sc(h), parent,
                           (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageA(b, WM_SETFONT, (WPARAM)g.fontUi, TRUE);
    WNDPROC prev = (WNDPROC)SetWindowLongPtrA(b, GWLP_WNDPROC, (LONG_PTR)btnSubclassProc);
    if (!gOrigBtnProc) gOrigBtnProc = prev;
    g.ctls.push_back({b, tab, subTab});
    return b;
}

// Borderless edit centred in a rounded box that the window paints.
HWND makeEdit(HWND parent, const char* text, RECT box, int id, int tab, bool numeric, int subTab = -1) {
    const int eh = 16;
    HWND e = CreateWindowExA(0, "EDIT", text, WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | (numeric ? ES_NUMBER : 0),
                             sc(box.left + 8), sc(box.top + (box.bottom - box.top - eh) / 2),
                             sc(box.right - box.left - 16), sc(eh), parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageA(e, WM_SETFONT, (WPARAM)g.fontUi, TRUE);
    g.ctls.push_back({e, tab, subTab});
    g.boxes.push_back({box, tab, subTab});
    return e;
}

void createControls(HWND hwnd) {
    const int tabW = (kPanelW - 8 * (kTabCount - 1)) / kTabCount;
    const char* tabNames[kTabCount] = {"Battle", "Evolve", "Code", "Scoring"};
    for (int i = 0; i < kTabCount; ++i) makeBtn(hwnd, tabNames[i], kPanelX + i * (tabW + 8), kTabsY, tabW, kTabH, ID_TAB_0 + i, -1);

    // battle
    g.btnPlay = makeBtn(hwnd, "Play", kPanelX, kBRowButtons, 66, 30, ID_BTN_PLAY, TAB_BATTLE);
    makeBtn(hwnd, "<", kPanelX + 72, kBRowButtons, 30, 30, ID_BTN_STEP_BACK, TAB_BATTLE);
    makeBtn(hwnd, "Step", kPanelX + 108, kBRowButtons, 48, 30, ID_BTN_STEP, TAB_BATTLE);
    makeBtn(hwnd, "Reset", kPanelX + 162, kBRowButtons, 54, 30, ID_BTN_RESET, TAB_BATTLE);
    makeBtn(hwnd, "Match 100", kPanelX + 222, kBRowButtons, 84, 30, ID_BTN_MATCH100, TAB_BATTLE);
    makeBtn(hwnd, "Save Replay", kPanelX + 312, kBRowButtons, kPanelW - 312, 30, ID_BTN_REPLAY, TAB_BATTLE);
    g.editSeed = makeEdit(hwnd, "1", {kPanelX + 44, kBRowSeed, kPanelX + 154, kBRowSeed + kRowH}, ID_EDIT_SEED,
                          TAB_BATTLE, true);
    makeBtn(hwnd, "Random", kPanelX + 162, kBRowSeed, 76, kRowH, ID_BTN_RANDOM, TAB_BATTLE);
    g.btnMap = makeBtn(hwnd, "Map", kPanelX + 246, kBRowSeed, kPanelW - 246, kRowH, ID_BTN_MAP, TAB_BATTLE);
    for (int i = 0; i < 5; ++i)
        g.speedBtns[i] = makeBtn(hwnd, kSpeedNames[i], kSpeedX + i * (kSpeedW + kSpeedGap), kBRowSpeed, kSpeedW, kRowH,
                                 ID_BTN_SPEED_0 + i, -2);
    for (int i = 0; i < 4; ++i) {
        RECT c = cardRect(i);
        makeBtn(hwnd, "Load .gb", c.right - 10 - kLoadW - 3 - kPickW, c.top + 8, kLoadW, kLoadH, ID_BTN_LOAD_0 + i, TAB_BATTLE);
        makeBtn(hwnd, "v", c.right - 10 - kPickW, c.top + 8, kPickW, kLoadH, ID_BTN_PICK_0 + i, TAB_BATTLE);
    }

    // evolve
    g.evNew = makeBtn(hwnd, "New run", kPanelX, kERow1, 100, 30, ID_EV_NEW, TAB_EVOLVE);
    g.evResume = makeBtn(hwnd, "Resume run...", kPanelX + 108, kERow1, 120, 30, ID_EV_RESUME, TAB_EVOLVE);
    g.evFrom = makeBtn(hwnd, "Start from...", kPanelX + 236, kERow1, kPanelW - 236, 30, ID_EV_FROM, TAB_EVOLVE);
    g.evSeed = makeEdit(hwnd, "", {kPanelX + 42, kERow2, kPanelX + 144, kERow2 + kRowH}, ID_EV_SEED, TAB_EVOLVE, true);
    g.evRandom = makeBtn(hwnd, "Random", kPanelX + 150, kERow2, 68, kRowH, ID_EV_RANDOM, TAB_EVOLVE);
    g.evThreads = makeEdit(hwnd, std::to_string(defaultThreads()).c_str(),
                           {kPanelX + 282, kERow2, kPanelX + 338, kERow2 + kRowH}, ID_EV_THREADS, TAB_EVOLVE, true);
    makeBtn(hwnd, "Folder", kPanelX + 346, kERow2, kPanelW - 346, kRowH, ID_EV_FOLDER, TAB_EVOLVE);
    g.evAuto = makeBtn(hwnd, "Auto-run", kPanelX, kERow3, 92, 32, ID_EV_AUTO, TAB_EVOLVE);
    g.evStep = makeBtn(hwnd, "Step", kPanelX + 98, kERow3, 54, 32, ID_EV_STEP, TAB_EVOLVE);
    makeBtn(hwnd, "Watch", kPanelX + 158, kERow3, 64, 32, ID_EV_WATCH, TAB_EVOLVE);
    makeBtn(hwnd, "Champ > B", kPanelX + 228, kERow3, 93, 32, ID_EV_CHAMP, TAB_EVOLVE);
    makeBtn(hwnd, "Best > B", kPanelX + 327, kERow3, kPanelW - 327, 32, ID_EV_BEST, TAB_EVOLVE);
    g.evShowPause = makeBtn(hwnd, "Pause show", kPanelR - 82, kShowY - 2, 82, 22, ID_EV_SHOW_PAUSE, TAB_EVOLVE);

    // code
    makeBtn(hwnd, "< Older", kPanelX, kERow1, 68, 30, ID_CODE_OLDER, TAB_CODE);
    makeBtn(hwnd, "Newer >", kPanelX + 73, kERow1, 68, 30, ID_CODE_NEWER, TAB_CODE);
    makeBtn(hwnd, "Latest", kPanelX + 146, kERow1, 56, 30, ID_CODE_LATEST, TAB_CODE);
    makeBtn(hwnd, "Copy", kPanelX + 207, kERow1, 52, 30, ID_CODE_COPY, TAB_CODE);
    makeBtn(hwnd, "Save .gb", kPanelX + 264, kERow1, 68, 30, ID_CODE_SAVE, TAB_CODE);
    makeBtn(hwnd, "Src: Champ v", kPanelX + 337, kERow1, kPanelW - 337, 30, ID_CODE_SOURCE, TAB_CODE);

    // scoring sub-tabs + presets
    makeBtn(hwnd, "Points & Evo", kPanelX, kSSubY, 108, kSSubH, ID_SC_SUB_0, TAB_SCORING, -1);
    makeBtn(hwnd, "Safeguards", kPanelX + 114, kSSubY, 96, kSSubH, ID_SC_SUB_0 + 1, TAB_SCORING, -1);
    makeBtn(hwnd, "Arena & Builds", kPanelX + 216, kSSubY, 114, kSSubH, ID_SC_SUB_0 + 2, TAB_SCORING, -1);
    makeBtn(hwnd, "Presets v", kPanelX + 336, kSSubY, kPanelW - 336, kSSubH, ID_SC_PRESETS, TAB_SCORING, -1);

    // scoring fields across sub-tabs 0..2
    for (int i = 0; i < kFieldCount; ++i)
        kFields[i].edit = makeEdit(hwnd, "", fieldEditRect(kFields[i]), ID_SC_FIELD_0 + i, TAB_SCORING, false, kFields[i].subTab);
    { // Browse... beside outsider (sub-tab 0, row 10) and holdout (sub-tab 1, row 1)
        const int bx = kPanelX + 132 + 196 + 6;
        makeBtn(hwnd, "Browse...", bx, kSRow0 + 10 * kSStep, kPanelR - bx, kSRowH, ID_SC_OUTSIDER_BROWSE, TAB_SCORING, 0);
        makeBtn(hwnd, "Browse...", bx, kSRow0 + 1 * kSStep, kPanelR - bx, kSRowH, ID_SC_HOLDOUT_BROWSE, TAB_SCORING, 1);
    }
    const int bw = (kPanelW - 24) / 4;
    const char* names[4] = {"Apply", "Defaults", "Load .cfg", "Save .cfg"};
    for (int i = 0; i < 4; ++i)
        makeBtn(hwnd, names[i], kPanelX + i * (bw + 8), kSButtonsY, bw, 30, ID_SC_APPLY + i, TAB_SCORING, -1);
    // allowed builds dropdown: always visible on Scoring tab above Apply
    makeBtn(hwnd, "Builds", kPanelX + 48, kSBuildY, kPanelR - (kPanelX + 48), kSRowH, ID_SC_BUILDS, TAB_SCORING, -1);
    updateBuildsEnabled();
}

void updateCodeDrag(int logY) {
    CodeView cv = codeView();
    if (!cv.have) return;
    const int vis = codeVisibleLines();
    const int maxScroll = std::max(0, (int)cv.lines.size() - vis);
    if (maxScroll <= 0) return;
    const float trackY = kCodeY + 8.0f, trackH = (float)(kClientH - 12 - kCodeY) - 16.0f;
    float frac = (logY - trackY) / std::max(1.0f, trackH);
    frac = std::max(0.0f, std::min(1.0f, frac));
    g.codeScroll = (int)(frac * maxScroll + 0.5f);
    invalidatePanel();
}

void updateScrubDrag(int logX) {
    if (g.battleMaxTick <= 0) return;
    float frac = (float)(logX - kPanelX) / (float)kPanelW;
    frac = std::max(0.0f, std::min(1.0f, frac));
    seekBattle((int)(frac * g.battleMaxTick + 0.5f));
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g.hwnd = hwnd;
            DragAcceptFiles(hwnd, TRUE);
            g.fontUi = CreateFontA(sc(-14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g.fontBold = CreateFontA(sc(-15), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g.fontSmall = CreateFontA(sc(-12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g.fontMono = CreateFontA(sc(-13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                                     FIXED_PITCH, "Consolas");
            g.brushBtn = CreateSolidBrush(cr(P_BTN));
            char exe[MAX_PATH] = {};
            GetModuleFileNameA(nullptr, exe, MAX_PATH);
            g.exeDir = fs::path(exe).parent_path().string();
            { // outsider/holdout bots given by name, e.g. "builder": next to the exe, then the repo's bots folder
                const fs::path d = g.exeDir;
                addBotSearchDir((d / "bots").string());
                addBotSearchDir(d.string());
                addBotSearchDir((d.parent_path().parent_path() / "bots").string()); // x64\Release -> repo
            }

            createControls(hwnd);
            for (int i = 0; i < 4; ++i) {
                CompileError err;
                g.slots[i].source = kDefaultScripts[i];
                compile(kDefaultScripts[i], g.slots[i].prog, err);
                g.slots[i].name = kDefaultNames[i];
            }
            loadGuiSettings();
            loadFieldsFrom(g.settings);
            applySpeed(1);
            showTab(TAB_BATTLE);
            resetMatch();
            return 0;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (code == EN_CHANGE && id >= ID_SC_FIELD_0 && id < ID_SC_FIELD_0 + kFieldCount) {
                if (!g.loadingFields) markScoringDirty(true);
                updateBuildsEnabled();
                return 0;
            }
            if (code != BN_CLICKED) return 0;
            if (id >= ID_TAB_0 && id <= ID_TAB_LAST) showTab(id - ID_TAB_0);
            // battle
            else if (id == ID_BTN_PLAY) {
                if (g.arena && g.arena->over()) resetMatch();
                setRunning(!g.running);
            } else if (id == ID_BTN_STEP_BACK) {
                if (g.arena) seekBattle(g.arena->tickCount() - 1);
            } else if (id == ID_BTN_STEP) { setRunning(false); stepMatch(1); }
            else if (id == ID_BTN_RESET) resetMatch();
            else if (id == ID_BTN_MATCH100) runQuickMatch100();
            else if (id == ID_BTN_MAP) toggleMap();
            else if (id == ID_BTN_RANDOM) {
                SetWindowTextA(g.editSeed, std::to_string(makeRandomSeed()).c_str());
                resetMatch();
            } else if (id == ID_BTN_REPLAY) saveReplayDialog();
            else if (id >= ID_BTN_SPEED_0 && id <= ID_BTN_SPEED_4) applySpeed(id - ID_BTN_SPEED_0);
            else if (id >= ID_BTN_LOAD_0 && id <= ID_BTN_LOAD_3) loadBotFromDialog(id - ID_BTN_LOAD_0);
            else if (id >= ID_BTN_PICK_0 && id <= ID_BTN_PICK_3) quickPickBot(id - ID_BTN_PICK_0, (HWND)lp);
            // evolve
            else if (id == ID_EV_NEW) newRun();
            else if (id == ID_EV_RESUME) resumeRun();
            else if (id == ID_EV_FROM) chooseStart();
            else if (id == ID_EV_RANDOM) {
                if (!E.running) SetWindowTextA(g.evSeed, std::to_string(makeRandomSeed()).c_str());
            } else if (id == ID_EV_FOLDER) openRunFolder();
            else if (id == ID_EV_AUTO) {
                if (E.running) stopWorker();
                else if (E.ev || newRun()) startWorker(-1);
            } else if (id == ID_EV_STEP) {
                if (!E.running && (E.ev || newRun())) startWorker(1);
            } else if (id == ID_EV_WATCH) watchGeneration();
            else if (id == ID_EV_CHAMP) championToBattle();
            else if (id == ID_EV_BEST) bestToBattle();
            else if (id == ID_EV_SHOW_PAUSE) {
                g.showcasePaused = !g.showcasePaused;
                InvalidateRect(g.evShowPause, nullptr, FALSE);
                invalidateShowcaseArea();
            }
            // code
            else if (id >= ID_CODE_OLDER && id <= ID_CODE_LATEST) codeNavigate(id);
            else if (id == ID_CODE_COPY) codeCopy();
            else if (id == ID_CODE_SAVE) codeSave();
            else if (id == ID_CODE_SOURCE) chooseCodeSource((HWND)lp);
            // scoring
            else if (id >= ID_SC_SUB_0 && id <= ID_SC_SUB_2) showScoringSubTab(id - ID_SC_SUB_0);
            else if (id == ID_SC_PRESETS) choosePreset((HWND)lp);
            else if (id == ID_SC_APPLY) applyScoring();
            else if (id == ID_SC_OUTSIDER_BROWSE) browseBotListField("outsider", "Outsider");
            else if (id == ID_SC_HOLDOUT_BROWSE) browseBotListField("holdout", "Holdout");
            else if (id == ID_SC_BUILDS) chooseBuilds((HWND)lp);
            else if (id == ID_SC_DEFAULTS) {
                EvolveSettings d;
                d.seed = g.settings.seed;
                loadFieldsFrom(d);
                g.scoringStatus = "Defaults loaded. Press Apply to use them.";
                invalidatePanel();
            } else if (id == ID_SC_LOAD) {
                std::string path, err;
                EvolveSettings s = g.settings;
                if (pickFile(false, "Settings (*.cfg)\0*.cfg\0All Files (*.*)\0*.*\0", nullptr, path)) {
                    if (loadSettingsFile(path, s, err)) {
                        const bool listed = !s.limits.buildTypes.empty();
                        loadFieldsFrom(s);
                        g.scoringStatus = "Loaded " + fileStem(path) + ".cfg. Press Apply to use it." +
                                          (listed ? " Its build_types list is ignored: the Builds dropdown decides." : "");
                    } else g.scoringStatus = "Not loaded. " + err;
                    invalidatePanel();
                }
            } else if (id == ID_SC_SAVE) {
                EvolveSettings s;
                std::string err, path = "scoring.cfg";
                if (!readFields(s, err)) g.scoringStatus = "Not saved. " + err;
                else if (pickFile(true, "Settings (*.cfg)\0*.cfg\0All Files (*.*)\0*.*\0", "cfg", path)) {
                    std::ofstream f(path, std::ios::binary);
                    f << settingsText(s);
                    f.close();
                    g.scoringStatus = f ? "Saved " + fileStem(path) + ".cfg." : "Failed to save " + fileStem(path) + ".cfg.";
                }
                invalidatePanel();
            }
            return 0;
        }

        case WM_DROPFILES: {
            HDROP drop = (HDROP)wp;
            POINT pt = {};
            DragQueryPoint(drop, &pt);
            const int lx = unsc(pt.x), ly = unsc(pt.y);
            char pathBuf[MAX_PATH] = {};
            if (DragQueryFileA(drop, 0, pathBuf, MAX_PATH) > 0) {
                const fs::path p(pathBuf);
                const std::string ext = p.extension().string();
                if (ext == ".gb" || ext == ".GB") {
                    int targetSlot = 0;
                    if (g.tab == TAB_BATTLE) {
                        for (int i = 0; i < 4; ++i) {
                            RECT c = cardRect(i);
                            if (lx >= c.left && lx <= c.right && ly >= c.top && ly <= c.bottom) targetSlot = i;
                        }
                    }
                    loadBotFromPath(targetSlot, p.string());
                    showTab(TAB_BATTLE);
                } else if (ext == ".cfg" || ext == ".CFG") {
                    EvolveSettings s = g.settings;
                    std::string err;
                    if (loadSettingsFile(p.string(), s, err)) {
                        loadFieldsFrom(s);
                        g.scoringStatus = "Loaded " + fileStem(p.string()) + ".cfg. Press Apply to use it.";
                        showTab(TAB_SCORING);
                    } else {
                        MessageBoxA(hwnd, err.c_str(), "Load Config Error", MB_ICONERROR);
                    }
                }
            }
            DragFinish(drop);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            const int lx = unsc((short)LOWORD(lp)), ly = unsc((short)HIWORD(lp));
            if (g.tab == TAB_BATTLE && lx >= kPanelX && lx <= kPanelR && ly >= kScrubY - 4 && ly <= kScrubY + kScrubH + 4) {
                g.scrubbing = true;
                SetCapture(hwnd);
                updateScrubDrag(lx);
                return 0;
            }
            if (g.tab == TAB_CODE && lx >= kPanelR - 14 && lx <= kPanelR && ly >= kCodeY && ly <= kClientH - 12) {
                g.codeDragging = true;
                SetCapture(hwnd);
                updateCodeDrag(ly);
                return 0;
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (g.scrubbing || g.codeDragging) {
                g.scrubbing = false;
                g.codeDragging = false;
                ReleaseCapture();
                invalidatePanel();
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            const int lx = unsc((short)LOWORD(lp)), ly = unsc((short)HIWORD(lp));
            if (g.scrubbing) { updateScrubDrag(lx); return 0; }
            if (g.codeDragging) { updateCodeDrag(ly); return 0; }
            int ntx = -1, nty = -1;
            if (lx >= kGridX && lx < kGridX + kGridPx && ly >= kGridY && ly < kGridY + kGridPx) {
                ntx = (lx - kGridX) / kCell;
                nty = (ly - kGridY) / kCell;
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
            }
            if (ntx != g.hoverTx || nty != g.hoverTy) {
                g.hoverTx = ntx;
                g.hoverTy = nty;
                invalidateArenaOnly();
                if (g.tab == TAB_BATTLE) invalidateBattleFooter();
                else if (g.tab == TAB_EVOLVE) invalidateShowcaseArea();
            }
            return 0;
        }

        case WM_MOUSELEAVE: {
            if (g.hoverTx >= 0 || g.hoverTy >= 0) {
                g.hoverTx = g.hoverTy = -1;
                invalidateArenaOnly();
                if (g.tab == TAB_BATTLE) invalidateBattleFooter();
                else if (g.tab == TAB_EVOLVE) invalidateShowcaseArea();
            }
            return 0;
        }

        case WM_APP_EVO:
            if (!E.running) return 0; // WM_APP_EVO_DONE is queued behind us and handles final cleanup
            E.dirty.store(false);
            // Keep E.posted == true while kPanelTimer runs so fast evolution never floods the
            // message queue and starves kShowTimer (WM_TIMER has lower priority than posted/paint msgs).
            SetTimer(hwnd, kPanelTimer, 200, nullptr);
            if (!S.arena && showcaseTab(g.tab)) {
                nextShowcase();
                if (S.arena) invalidateShowcaseArea();
            }
            if (g.tab == TAB_EVOLVE || g.tab == TAB_CODE) invalidatePanel();
            return 0;

        case WM_APP_EVO_DONE:
            if (!E.running && E.th.joinable()) E.th.join();
            KillTimer(hwnd, kPanelTimer);
            E.dirty.store(false);
            E.posted.store(false);
            updateControlStates();
            InvalidateRect(g.evAuto, nullptr, FALSE);
            if (!S.arena && showcaseTab(g.tab)) {
                nextShowcase();
                if (S.arena) invalidateShowcaseArea();
            }
            if (g.tab == TAB_EVOLVE || g.tab == TAB_CODE) invalidatePanel();
            return 0;

        case WM_MOUSEWHEEL: {
            const int notches = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
            if (g.tab == TAB_CODE) {
                g.codeScroll -= notches * 3;
                if (g.codeScroll < 0) g.codeScroll = 0;
                invalidatePanel();
                return 0;
            }
            if (g.tab == TAB_EVOLVE) {
                POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)};
                ScreenToClient(hwnd, &pt);
                const int lx = unsc(pt.x), ly = unsc(pt.y);
                if (lx >= kPanelX && lx <= kPanelR && ly >= kEventsY && ly <= kEventsY + kEventsH) {
                    int totalEv = 0;
                    {
                        std::lock_guard<std::mutex> lk(E.mx);
                        totalEv = (int)E.events.size();
                    }
                    g.eventsScroll = std::max(0, std::min(std::max(0, totalEv - 4), g.eventsScroll + notches));
                    invalidatePanel();
                    return 0;
                }
            }
            break;
        }

        case WM_DRAWITEM:
            drawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
            return TRUE;

        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            const bool dis = !IsWindowEnabled((HWND)lp);
            SetTextColor(dc, cr(dis ? P_MUTED : P_TEXT));
            SetBkColor(dc, cr(P_BTN));
            return (LRESULT)g.brushBtn;
        }

        case WM_TIMER:
            if (wp == kBattleTimer) stepMatch(g.ticksPerFrame);
            else if (wp == kShowTimer && showcaseTab(g.tab)) showcaseTick();
            else if (wp == kPanelTimer) {
                if (E.dirty.exchange(false)) {
                    if (!S.arena && showcaseTab(g.tab)) {
                        nextShowcase();
                        if (S.arena) invalidateShowcaseArea();
                    }
                    if (g.tab == TAB_EVOLVE || g.tab == TAB_CODE) invalidatePanel();
                } else {
                    KillTimer(hwnd, kPanelTimer);
                    E.posted.store(false);
                    if (E.dirty.load()) postUpdate(); // close race if worker finished just before posted=false
                }
            }
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            // The showcase invalidates the arena and the strip under the Evolve panel every frame. Their
            // bounding box spans the whole window, so check the real update region: if nothing in the
            // panel above the strip is invalid, repaint only the strip. Redrawing the whole Evolve panel
            // every frame starved the frame timer while evolution kept the CPU busy.
            bool stripOnly = false;
            if (g.tab == TAB_EVOLVE && g.memDC) {
                HRGN upd = CreateRectRgn(0, 0, 0, 0);
                if (GetUpdateRgn(hwnd, upd, FALSE) != ERROR) {
                    const RECT above = {sc(kPanelX - 4), 0, sc(kClientW), sc(kShowY - 2)};
                    const RECT strip = {sc(kPanelX - 4), sc(kShowY - 2), sc(kClientW), sc(kClientH)};
                    stripOnly = !RectInRegion(upd, &above) && RectInRegion(upd, &strip);
                }
                DeleteObject(upd);
            }
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return 0; }
            const bool freshBuf = !g.memDC || g.memW != w || g.memH != h;
            if (freshBuf) {
                if (g.memDC) {
                    SelectObject(g.memDC, g.memOld);
                    DeleteObject(g.memBmp);
                    DeleteDC(g.memDC);
                }
                g.memDC = CreateCompatibleDC(hdc);
                g.memBmp = CreateCompatibleBitmap(hdc, w, h);
                g.memOld = SelectObject(g.memDC, g.memBmp);
                g.memW = w;
                g.memH = h;
            }
            const RECT& pr = ps.rcPaint;
            const bool paintArena = freshBuf || pr.left < sc(kPanelX - 4);
            const bool paintPanel = freshBuf || pr.right > sc(kPanelX - 4);
            if (freshBuf) stripOnly = false;
            g.panelStripOnly = stripOnly && paintPanel;
            const EvoSnap es = (paintPanel && g.tab == TAB_EVOLVE && !g.panelStripOnly) ? captureEvoSnap() : EvoSnap();
            const CodeView cv = (paintPanel && g.tab == TAB_CODE) ? codeView() : CodeView();
            if (paintPanel && g.tab == TAB_CODE) clampCodeScroll(cv);
            {
                gp::Graphics gr(g.memDC);
                gr.ScaleTransform(g.dpiScale, g.dpiScale);
                drawShapes(gr, paintArena, paintPanel, es, cv);
            }
            if (paintPanel) drawText(g.memDC, es, cv);
            g.panelStripOnly = false;
            BitBlt(hdc, pr.left, pr.top, pr.right - pr.left, pr.bottom - pr.top, g.memDC, pr.left, pr.top, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CLOSE:
            if (E.running) {
                E.stopReq = true;
                if (E.th.joinable()) E.th.join(); // finishes the current generation, then the run is saved
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kBattleTimer);
            KillTimer(hwnd, kShowTimer);
            KillTimer(hwnd, kPanelTimer);
            if (E.th.joinable()) { E.stopReq = true; E.th.join(); }
            DeleteObject(g.fontUi);
            DeleteObject(g.fontBold);
            DeleteObject(g.fontSmall);
            DeleteObject(g.fontMono);
            DeleteObject(g.brushBtn);
            if (g.memDC) {
                SelectObject(g.memDC, g.memOld);
                DeleteObject(g.memBmp);
                DeleteDC(g.memDC);
                g.memDC = nullptr;
                g.memBmp = nullptr;
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void enableDpiAwareness() {
    if (HMODULE u = GetModuleHandleA("user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        auto fn = reinterpret_cast<SetDpiCtxFn>(reinterpret_cast<void*>(GetProcAddress(u, "SetProcessDpiAwarenessContext")));
        if (fn && fn((HANDLE)(INT_PTR)-4 /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */)) return;
        using SetDpiFn = BOOL(WINAPI*)();
        if (auto fn2 = reinterpret_cast<SetDpiFn>(reinterpret_cast<void*>(GetProcAddress(u, "SetProcessDPIAware"))))
            fn2();
    }
}

bool handleShortcut(const MSG& msg) {
    if (msg.message != WM_KEYDOWN) return false;
    HWND focus = GetFocus();
    char cls[32] = {};
    if (focus) GetClassNameA(focus, cls, sizeof cls);
    const bool inEdit = std::strcmp(cls, "Edit") == 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

    if (msg.wParam == VK_TAB && inEdit) {
        std::vector<HWND> edits;
        for (const auto& c : g.ctls) {
            if (!IsWindowVisible(c.h) || !IsWindowEnabled(c.h)) continue;
            char ec[32] = {};
            GetClassNameA(c.h, ec, sizeof ec);
            if (std::strcmp(ec, "Edit") == 0) edits.push_back(c.h);
        }
        auto it = std::find(edits.begin(), edits.end(), focus);
        if (it != edits.end() && edits.size() > 1) {
            size_t idx = (size_t)(it - edits.begin());
            idx = shift ? (idx + edits.size() - 1) % edits.size() : (idx + 1) % edits.size();
            SetFocus(edits[idx]);
            SendMessageA(edits[idx], EM_SETSEL, 0, -1);
            return true;
        }
    }
    if (msg.wParam == VK_RETURN && focus == g.editSeed) { resetMatch(); return true; }
    if (ctrl && msg.wParam >= '1' && msg.wParam <= '4') {
        showTab((int)(msg.wParam - '1'));
        return true;
    }
    if (ctrl && msg.wParam == 'C' && !inEdit && g.tab == TAB_CODE) { codeCopy(); return true; }
    if (inEdit) return false;

    if (msg.wParam == VK_SPACE) {
        if (g.tab == TAB_BATTLE) {
            if (g.arena && g.arena->over()) resetMatch();
            setRunning(!g.running);
            return true;
        }
        if (g.tab == TAB_EVOLVE) {
            if (E.running) stopWorker();
            else if (E.ev || newRun()) startWorker(-1);
            return true;
        }
    } else if (msg.wParam == VK_OEM_PERIOD || msg.wParam == VK_RIGHT) {
        if (g.tab == TAB_BATTLE) { setRunning(false); stepMatch(1); return true; }
        if (g.tab == TAB_EVOLVE && !E.running && (E.ev || newRun())) { startWorker(1); return true; }
        if (g.tab == TAB_CODE) { codeNavigate(ID_CODE_NEWER); return true; }
    } else if (msg.wParam == VK_OEM_COMMA || msg.wParam == VK_LEFT) {
        if (g.tab == TAB_BATTLE && g.arena) { seekBattle(g.arena->tickCount() - 1); return true; }
        if (g.tab == TAB_CODE) { codeNavigate(ID_CODE_OLDER); return true; }
    } else if (msg.wParam == 'R' && g.tab == TAB_BATTLE) {
        resetMatch();
        return true;
    } else if (msg.wParam >= '1' && msg.wParam <= '5' && (g.tab == TAB_BATTLE || g.tab == TAB_EVOLVE)) {
        applySpeed((int)(msg.wParam - '1'));
        return true;
    } else if (g.tab == TAB_CODE) {
        const int vis = codeVisibleLines();
        if (msg.wParam == VK_NEXT) { g.codeScroll += vis; invalidatePanel(); return true; }
        if (msg.wParam == VK_PRIOR) { g.codeScroll = std::max(0, g.codeScroll - vis); invalidatePanel(); return true; }
        if (msg.wParam == VK_HOME) { g.codeScroll = 0; invalidatePanel(); return true; }
        if (msg.wParam == VK_END) { g.codeScroll = 1000000; invalidatePanel(); return true; }
    }
    return false;
}

} // namespace

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow) {
    enableDpiAwareness();
    {
        HDC sdc = GetDC(nullptr);
        const float dpi = sdc ? GetDeviceCaps(sdc, LOGPIXELSX) / 96.0f : 1.0f;
        if (sdc) ReleaseDC(nullptr, sdc);
        RECT work = {};
        SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
        const float maxW = work.right > work.left ? (work.right - work.left - 32) / (float)kClientW : dpi;
        const float maxH = work.bottom > work.top ? (work.bottom - work.top - 52) / (float)kClientH : dpi;
        g.dpiScale = std::max(0.75f, std::min(dpi, std::min(maxW, maxH)));
    }
    gp::GdiplusStartupInput gsi;
    ULONG_PTR gdipToken = 0;
    gp::GdiplusStartup(&gdipToken, &gsi, nullptr);
    setWorkerThreadHook(lowerThreadPriority);

    WNDCLASSA wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = "GridBotsWin32Gui";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassA(&wc);

    RECT wr = {0, 0, sc(kClientW), sc(kClientH)};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&wr, style, FALSE);
    HWND hwnd = CreateWindowA(wc.lpszClassName, "GridBots", style, CW_USEDEFAULT, CW_USEDEFAULT,
                              wr.right - wr.left, wr.bottom - wr.top, nullptr, nullptr, hInst, nullptr);
    useDarkTitleBar(hwnd);
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        if (handleShortcut(msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    gBg.bmp.reset(); // GDI+ objects must go before GDI+ shuts down
    gp::GdiplusShutdown(gdipToken);
    return 0;
}
