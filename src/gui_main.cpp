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
constexpr uint32_t P_BTN_HI = 0x3a414d;
constexpr uint32_t P_TEXT = 0xe6e8ec;
constexpr uint32_t P_MUTED = 0x9aa3b0;
constexpr uint32_t P_BATTERY = 0xf5c542;
constexpr uint32_t P_BLOCKED = 0x77ffdd;
constexpr uint32_t P_GO = 0x2f6b4a;  // auto-run button while running
constexpr uint32_t P_BOT[4] = {0xff5d5d, 0x4ee08a, 0x5aa2ff, 0xd98bff};
constexpr uint32_t P_WALL = 0x16244a, P_WALL_EDGE = 0x3b6fd6; // maze walls, same as viewer/replay.html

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
constexpr UINT_PTR kBattleTimer = 1, kShowTimer = 2;
constexpr UINT WM_APP_EVO = WM_APP + 1;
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
constexpr int kLoadW = 76, kLoadH = 24;
constexpr int kSpeedX = kPanelX + 50, kSpeedW = 64, kSpeedGap = 4;
// evolve tab
constexpr int kERow1 = 84, kERow2 = 122, kERow3 = 196; // the speed row (kBRowSpeed) is shared with Battle
constexpr int kStatsY = 236, kStatsH = 104, kChartY = 348, kChartH = 150, kEventsY = 506, kEventsH = 104,
              kShowY = 618;
// code tab
constexpr int kCodeHeadY = 120, kCodeY = 200, kCodeLineH = 16, kCodeGutter = 44;
// scoring tab
constexpr int kSRow0 = 100, kSStep = 28, kSRowH = 25;

enum Tab { TAB_BATTLE, TAB_EVOLVE, TAB_CODE, TAB_SCORING };
constexpr int kTabCount = 4;
// The showcase battle plays in the arena on these tabs.
inline bool showcaseTab(int t) { return t == TAB_EVOLVE || t == TAB_CODE; }

enum ControlId {
    ID_TAB_0 = 100, ID_TAB_LAST = ID_TAB_0 + kTabCount - 1,
    ID_BTN_PLAY = 110, ID_BTN_STEP, ID_BTN_RESET, ID_BTN_REPLAY, ID_EDIT_SEED, ID_BTN_RANDOM, ID_BTN_MAP,
    ID_BTN_LOAD_0 = 200, ID_BTN_LOAD_3 = 203,
    ID_BTN_SPEED_0 = 300, ID_BTN_SPEED_4 = 304,
    ID_EV_NEW = 400, ID_EV_RESUME, ID_EV_FROM, ID_EV_SEED, ID_EV_RANDOM, ID_EV_THREADS,
    ID_EV_AUTO, ID_EV_STEP, ID_EV_WATCH, ID_EV_CHAMP,
    ID_SC_APPLY = 500, ID_SC_DEFAULTS, ID_SC_LOAD, ID_SC_SAVE,
    ID_SC_FIELD_0 = 600,
    ID_CODE_OLDER = 700, ID_CODE_NEWER, ID_CODE_LATEST, ID_CODE_SAVE,
    ID_MENU_SLOT1 = 900, ID_MENU_ALL4, ID_MENU_FILE
};

const char* kSpeedNames[5] = {"Slow", "Normal", "Fast", "5x", "25x"};
const char* kActNames[8] = {"wait", "move", "turn", "scan", "scan", "attack", "defend", "refuel"};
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

// Editable settings on the Scoring tab. Keys are the same as settings.cfg.
struct Field {
    const char* label;
    const char* key;
    int col;  // 0 left, 1 right, 2 wide
    int row;
    HWND edit = nullptr;
};
Field kFields[] = {
    {"Placement 1st-4th", "w_place", 2, 0},
    {"Per kill", "w_kill", 0, 1},           {"Per damage point", "w_damage", 1, 1},
    {"Per refuel", "w_refuel", 0, 2},       {"Refuel cap", "refuel_cap", 1, 2},
    {"Per tick alive", "w_survival", 0, 3}, {"Per strike", "w_strike", 1, 3},
    {"Strike cap", "strike_cap", 0, 4},
    {"Rounds / gen", "rounds", 0, 6},       {"Confidence (SE)", "confidence", 1, 6},
    {"Margin (pts)", "margin", 0, 7},       {"Bench every", "bench_every", 1, 7},
    {"Bench rounds", "bench_rounds", 0, 8}, {"Replay every", "replay_every", 1, 8},
    {"Outsider bot(s)", "outsider", 2, 9},
    {"Outsider rounds", "outsider_rounds", 0, 10}, {"Outsider weight", "outsider_weight", 1, 10},
    {"Confirm rounds", "confirm_rounds", 0, 11},   {"Confirm (SE)", "confirm_confidence", 1, 11},
    {"Prune every", "prune_every", 0, 12},         {"Prune rounds", "prune_rounds", 1, 12},
    {"Attack damage", "attack_damage", 0, 14}, {"Attack range", "attack_range", 1, 14},
    {"Scan range", "scan_range", 0, 15},       {"Script budget", "budget", 1, 15},
    {"Batteries", "batteries", 0, 16},         {"Start energy", "start_energy", 1, 16},
    {"Map (open/maze)", "map", 0, 17},         {"Wall density %", "wall_density", 1, 17},
    {"Map seed", "map_seed", 0, 18},
};
constexpr int kFieldCount = (int)(sizeof(kFields) / sizeof(kFields[0]));
const struct { const char* title; int row; } kSections[] = {
    {"Battle points", -1}, {"Evolution", 5}, {"Arena rules", 13}};

RECT fieldEditRect(const Field& f) {
    const int y = kSRow0 + f.row * kSStep;
    if (f.col == 2) return {kPanelX + 132, y, kPanelX + 132 + 160, y + kSRowH};
    const int x = f.col == 0 ? kPanelX + 132 : kPanelX + 132 + 212;
    return {x, y, x + 76, y + kSRowH};
}
RECT fieldLabelRect(const Field& f) {
    const int y = kSRow0 + f.row * kSStep;
    const int x = f.col == 1 ? kPanelX + 220 : kPanelX;
    return {x, y, x + 124, y + kSRowH};
}
int sectionY(int row) { return kSRow0 + row * kSStep + 4; }
constexpr int kSButtonsY = kSRow0 + 19 * kSStep + 4; // 636: buttons, status and one hint line fit above 712

// ---------------------------------------------------------------- state
struct BotSlot {
    std::string name, path, source;
    Program prog;
};

struct Ctl {
    HWND h;
    int tab; // -1 = always visible, -2 = Battle and Evolve tabs
};

struct AppState {
    HWND hwnd = nullptr;
    int tab = TAB_BATTLE;
    std::vector<Ctl> ctls;
    std::vector<std::pair<RECT, int>> boxes; // rounded edit backdrops per tab

    // battle
    HWND btnPlay = nullptr, editSeed = nullptr, btnMap = nullptr;
    HWND speedBtns[5] = {};
    uint64_t seed = 1;
    BotSlot slots[4];
    std::unique_ptr<Arena> arena;
    std::unique_ptr<Replay> replay;
    bool running = false;
    int speedIdx = 1, timerMs = 40, ticksPerFrame = 1;

    // settings used by battles and new runs
    EvolveSettings settings;
    std::string scoringStatus = "Edit values and press Apply.";

    // evolve tab
    HWND evSeed = nullptr, evThreads = nullptr, evAuto = nullptr, evFrom = nullptr;
    int startMode = 0; // 0 = battle slot 1, 1 = all four battle bots, 2 = file
    std::string startFile, startFileSource;
    std::string exeDir;

    // code tab
    int codeIndex = -1;  // champion history index being viewed; -1 = follow the latest
    int codeScroll = 0;  // first visible line

    HFONT fontUi = nullptr, fontBold = nullptr, fontSmall = nullptr, fontMono = nullptr;
    HBRUSH brushBtn = nullptr;
} g;

// ---- evolution worker and its published snapshot ----
struct HistPt { int gen; double champPpr; double bench; };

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

    std::mutex mx; // guards everything below
    int nextGen = 0;
    Genome champ;
    bool hasChamp = false;
    std::array<Genome, 4> contestants;
    std::array<std::string, 4> labels;
    int contestGen = -1;
    std::vector<HistPt> hist;
    std::deque<std::string> events;
    int takeovers = 0, tierWins[4] = {0, 0, 0, 0};
    double lastBench = -1;
    int lastBenchGen = -1;
    double lastOutsider = -1; // champion points/round in the outsider rounds of the last generation
    int rejected = 0;         // takeovers stopped by confirmation
    int prunes = 0;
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
    char buf[256] = {};
    GetWindowTextA(h, buf, sizeof buf);
    return buf;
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
    RECT r = {kPanelX - 4, 0, kClientW, kClientH};
    InvalidateRect(g.hwnd, &r, FALSE);
}

// ---------------------------------------------------------------- battle tab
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
    std::vector<const Program*> progs;
    std::vector<std::string> names;
    for (int i = 0; i < 4; ++i) {
        progs.push_back(&g.slots[i].prog);
        names.push_back(g.slots[i].name);
    }
    g.arena = std::make_unique<Arena>(g.settings.rules, progs, g.seed);
    g.replay = std::make_unique<Replay>(*g.arena, names, g.seed);
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void stepMatch(int steps) {
    if (!g.arena || g.arena->over()) { setRunning(false); return; }
    for (int i = 0; i < steps && !g.arena->over(); ++i) {
        g.arena->tick();
        if (g.replay) g.replay->capture(*g.arena);
    }
    if (g.arena->over()) setRunning(false);
    InvalidateRect(g.hwnd, nullptr, FALSE);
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
void showTab(int tab) {
    g.tab = tab;
    for (auto& c : g.ctls) {
        bool vis = c.tab == -1 || c.tab == tab || (c.tab == -2 && (tab == TAB_BATTLE || tab == TAB_EVOLVE));
        ShowWindow(c.h, vis ? SW_SHOW : SW_HIDE);
    }
    if (showcaseTab(tab)) SetTimer(g.hwnd, kShowTimer, (UINT)g.timerMs, nullptr);
    else KillTimer(g.hwnd, kShowTimer);
    if (tab != TAB_BATTLE) setRunning(false);
    for (int i = 0; i < kTabCount; ++i) InvalidateRect(GetDlgItem(g.hwnd, ID_TAB_0 + i), nullptr, FALSE);
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- scoring tab
void loadFieldsFrom(const EvolveSettings& s) {
    auto m = settingsMap(s);
    for (auto& f : kFields) SetWindowTextA(f.edit, m[f.key].c_str());
}

// The Battle tab's Map button and the Scoring tab's map field show the same setting.
void syncMapControls() {
    for (auto& f : kFields)
        if (std::strcmp(f.key, "map") == 0)
            SetWindowTextA(f.edit, g.settings.rules.map == MAP_MAZE ? "maze" : "open");
    InvalidateRect(g.btnMap, nullptr, FALSE);
}

void toggleMap() {
    g.settings.rules.map = g.settings.rules.map == MAP_MAZE ? MAP_OPEN : MAP_MAZE;
    syncMapControls();
    resetMatch();
}

// Reads every field into `out`. On failure names the field.
bool readFields(EvolveSettings& out, std::string& err) {
    EvolveSettings s = g.settings;
    for (auto& f : kFields) {
        if (!applySetting(s, f.key, getText(f.edit), err)) {
            err = std::string(f.label) + ": " + err;
            return false;
        }
    }
    if (s.rounds < 1) { err = "Rounds / gen must be at least 1"; return false; }
    out = s;
    return true;
}

void applyScoring() {
    EvolveSettings s;
    std::string err;
    if (!readFields(s, err)) {
        g.scoringStatus = "Not applied. " + err;
        invalidatePanel();
        return;
    }
    g.settings = s;
    InvalidateRect(g.btnMap, nullptr, FALSE);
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
                std::ofstream(fs::path(E.dir) / "settings.cfg", std::ios::binary) << settingsText(rs);
                std::ofstream(fs::path(E.dir) / "settings_history.txt", std::ios::app)
                    << "# from generation " << E.nextGen << "\n" << settingsText(rs) << "\n";
                E.events.push_back("gen " + std::to_string(E.nextGen) + ": settings changed");
                g.scoringStatus = "Applied to battles, new runs and the loaded run.";
            }
        }
    }
    invalidatePanel();
}

// ---------------------------------------------------------------- evolve tab
void postUpdate() {
    if (!E.posted.exchange(true)) PostMessageA(g.hwnd, WM_APP_EVO, 0, 0);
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
            E.hist.push_back({r.gen, r.slots[r.winner].points / rounds, r.bench});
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
            if (r.outsiderRounds > 0) E.lastOutsider = r.slots[r.winner].outPoints / r.outsiderRounds;
            if (r.bench >= 0) {
                E.lastBench = r.bench;
                E.lastBenchGen = r.gen;
                pushEvent("gen " + std::to_string(r.gen) + ": benchmark " + fmtNum(r.bench) + " pts/round");
            }
            E.gps = secs > 0 ? done / secs : 0;
        }
        postUpdate();
    }
    {
        std::lock_guard<std::mutex> lk(E.mx);
        pushEvent("stopped before generation " + std::to_string(E.nextGen));
    }
    E.running = false;
    postUpdate();
}

void startWorker(int maxSteps) {
    if (!E.ev || E.running) return;
    if (E.th.joinable()) E.th.join();
    // Threads can be changed between sessions without affecting results.
    int t = std::atoi(getText(g.evThreads).c_str());
    E.settings.threads = std::max(1, t);
    E.ev->setSettings(E.settings);
    if (!E.ev->outsiderError().empty()) {
        std::lock_guard<std::mutex> lk(E.mx);
        pushEvent("outsider rounds are off: " + E.ev->outsiderError());
    }
    E.stopReq = false;
    E.running = true;
    E.th = std::thread(evoWorker, maxSteps);
    InvalidateRect(g.evAuto, nullptr, FALSE);
}

void stopWorker() {
    E.stopReq = true;
    InvalidateRect(g.evAuto, nullptr, FALSE);
}

void resetEvoSnapshot() {
    std::lock_guard<std::mutex> lk(E.mx);
    E.hist.clear();
    E.events.clear();
    E.takeovers = 0;
    for (int& w : E.tierWins) w = 0;
    E.lastBench = -1;
    E.lastBenchGen = -1;
    E.lastOutsider = -1;
    E.rejected = 0;
    E.prunes = 0;
    E.gps = 0;
    E.contestGen = -1;
    E.hasChamp = false;
    E.champHist.clear();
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
    std::vector<std::string> srcs;
    if (g.startMode == 2) srcs.push_back(g.startFileSource);
    else if (g.startMode == 1) for (auto& s : g.slots) srcs.push_back(s.source);
    else srcs.push_back(g.slots[0].source);

    EvolveSettings s = g.settings;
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
        p.bench = c.size() > 22 && !c[22].empty() ? std::atof(c[22].c_str()) : -1;
        E.hist.push_back(p);
        if (c[2] == "1") {
            ++E.takeovers;
            const std::string lab = c[4 + 4 * winner];
            if (lab.rfind("micro", 0) == 0) ++E.tierWins[(int)Tier::Micro];
            else if (lab.rfind("local", 0) == 0) ++E.tierWins[(int)Tier::Local];
            else if (lab.rfind("macro", 0) == 0) ++E.tierWins[(int)Tier::Macro];
        }
        if (p.bench >= 0) { E.lastBench = p.bench; E.lastBenchGen = p.gen; }
        // columns added with outsider rounds, confirmation and pruning (older logs stop at 23)
        if (c.size() > 23 + (size_t)winner && !c[23 + winner].empty()) E.lastOutsider = std::atof(c[23 + winner].c_str());
        if (c.size() > 28 && c[28] == "0") ++E.rejected;
        if (c.size() > 30 && std::atoi(c[30].c_str()) > 0) ++E.prunes;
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
void loadChampionFiles(const std::string& dir) {
    std::vector<ChampEntry> list;
    std::error_code ec;
    for (auto& f : fs::directory_iterator(fs::path(dir) / "champions", ec)) {
        int gen = 0, id = 0;
        const std::string name = f.path().filename().string();
        if (!parseChampionFileName(name, gen, id)) continue;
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
    E.dir = dir;
    E.settings = s;
    SetWindowTextA(g.evSeed, std::to_string(s.seed).c_str());
    loadHistory(dir);
    loadChampionFiles(dir);
    g.codeIndex = -1;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        E.nextGen = nextGen;
        E.champ = champ;
        E.hasChamp = true;
        pushEvent("resumed at generation " + std::to_string(nextGen) + ", champion #" + std::to_string(champ.id));
    }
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
    syncMapControls();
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
    S.gen = gen;
    S.holdFrames = 0;
}

void showcaseTick() {
    if (!S.arena) { nextShowcase(); }
    else if (S.arena->over()) {
        if (++S.holdFrames * g.timerMs > 1500) nextShowcase(); // pause on the result briefly
    } else {
        for (int i = 0; i < g.ticksPerFrame && !S.arena->over(); ++i) S.arena->tick();
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- code tab model
struct CodeView {
    bool have = false;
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
    while (std::getline(in, line)) out.push_back(line);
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

CodeView codeView() {
    CodeView v;
    std::string prevSource;
    {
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
    }
    if (!v.have) return v;
    v.lines = splitLines(v.cur.source);
    // The diff only changes when the viewed champion does; cache it across repaints.
    static int cacheId = -2, cachePrev = -2;
    static std::vector<char> cacheAdded;
    static int cacheA = 0, cacheR = 0;
    if (cacheId != v.cur.id || cachePrev != v.prevId) {
        if (v.prevId >= 0) diffLines(splitLines(prevSource), v.lines, cacheAdded, cacheA, cacheR);
        else { cacheAdded.assign(v.lines.size(), 0); cacheA = cacheR = 0; }
        cacheId = v.cur.id;
        cachePrev = v.prevId;
    }
    v.added = cacheAdded;
    v.addedCount = cacheA;
    v.removedCount = cacheR;
    return v;
}

int codeVisibleLines() { return (kClientH - 12 - kCodeY - 16) / kCodeLineH; }

void clampCodeScroll(const CodeView& v) {
    const int maxScroll = std::max(0, (int)v.lines.size() - codeVisibleLines());
    g.codeScroll = std::max(0, std::min(g.codeScroll, maxScroll));
}

void codeNavigate(int id) {
    int total;
    {
        std::lock_guard<std::mutex> lk(E.mx);
        total = (int)E.champHist.size();
    }
    if (total == 0) return;
    int idx = g.codeIndex < 0 ? total - 1 : std::min(g.codeIndex, total - 1);
    if (id == ID_CODE_OLDER) g.codeIndex = std::max(0, idx - 1);
    else if (id == ID_CODE_NEWER) g.codeIndex = idx + 1 >= total - 1 ? -1 : idx + 1;
    else if (id == ID_CODE_LATEST) g.codeIndex = -1;
    InvalidateRect(GetDlgItem(g.hwnd, ID_CODE_LATEST), nullptr, FALSE);
    invalidatePanel();
}

void codeSave() {
    CodeView v = codeView();
    if (!v.have) return;
    std::string path = "champion_" + std::to_string(v.cur.id) + ".gb";
    if (!pickFile(true, "GridBots Scripts (*.gb)\0*.gb\0All Files (*.*)\0*.*\0", "gb", path)) return;
    std::ofstream f(path, std::ios::binary);
    f << "# GridBots champion #" << v.cur.id << " (generation " << v.cur.gen << ", " << v.cur.tier << ")\n";
    if (!v.cur.edits.empty()) f << "# edits: " << v.cur.edits << "\n";
    f << "\n" << v.cur.source;
}

// Syntax colours for the code view.
uint32_t tokenColor(const std::string& w) {
    static const std::set<std::string> kw = {"if", "elif", "else", "end", "while", "break", "then", "and", "or", "not"};
    static const std::set<std::string> act = {"move", "turn", "scan", "attack", "defend", "refuel", "wait",
                                              "left", "right", "back", "ahead", "forward", "at"};
    static const std::set<std::string> fn = {"rand", "abs", "min", "max", "dist", "mem"};
    if (kw.count(w)) return 0xd98bff;
    if (act.count(w)) return 0x5aa2ff;
    if (fn.count(w)) return 0x77ffdd;
    if (!w.empty() && std::isdigit((unsigned char)w[0])) return 0x4ee08a;
    if (!w.empty() && std::isupper((unsigned char)w[0])) return P_BATTERY;
    return P_TEXT;
}

// ---------------------------------------------------------------- drawing
// The arena floor, grid lines and walls only change when the map does, so they are
// drawn once into a bitmap and copied every frame (the showcase repaints up to 60 times a second).
struct ArenaBackground {
    std::unique_ptr<gp::Bitmap> bmp;
    std::vector<char> walls; // the wall grid it was drawn for (empty = open arena)
    int wallW = 0;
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

void drawArena(gp::Graphics& gr, const Arena* view) {
    static const std::vector<char> kOpen;
    const std::vector<char>& wg = view && view->hasWalls() ? view->wallGrid() : kOpen;
    const int W = view ? view->rules().width : 40, H = view ? view->rules().height : 40;
    const int bw = kGridX * 2 + kGridPx, bh = kGridY * 2 + kGridPx;
    if (!gBg.bmp || gBg.walls != wg || gBg.wallW != W) {
        gBg.bmp = std::make_unique<gp::Bitmap>(bw, bh, PixelFormat32bppPARGB);
        gp::Graphics bgr(gBg.bmp.get());
        drawArenaStatic(bgr, wg, W, H);
        gBg.walls = wg;
        gBg.wallW = W;
    }
    gr.SetInterpolationMode(gp::InterpolationModeNearestNeighbor);
    gr.DrawImage(gBg.bmp.get(), 0, 0, bw, bh); // explicit size: no DPI scaling
    if (!view) return;
    const Arena& a = *view;
    const float S_ = (float)kCell;
    auto cellX = [&](int tx) { return (float)(kGridX + tx * kCell); };
    auto cellY = [&](int ty) { return (float)(kGridY + ty * kCell); };
    auto inGrid = [](int tx, int ty) { return tx >= 0 && ty >= 0 && tx < 40 && ty < 40; };
    gr.SetSmoothingMode(gp::SmoothingModeNone);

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
        gp::Pen facing(gc(P_ARENA), 3);
        gr.DrawLine(&facing, cx, cy, cx + Arena::DX[r.dir] * S_ * 0.42f, cy + Arena::DY[r.dir] * S_ * 0.42f);
    }

    gr.SetSmoothingMode(gp::SmoothingModeNone);
    for (const auto& hit : a.events().hits) {
        const Robot& t = a.robots()[hit.target];
        gp::Pen fp(gc(hit.landed ? 0xffffff : P_BLOCKED), 3);
        gr.DrawRectangle(&fp, (INT)cellX(t.x) + 2, (INT)cellY(t.y) + 2, kCell - 4, kCell - 4);
    }
}

struct ChartData {
    std::vector<std::pair<int, double>> pts;
};

ChartData chartData() {
    ChartData d;
    std::lock_guard<std::mutex> lk(E.mx);
    for (auto& h : E.hist) if (h.bench >= 0) d.pts.emplace_back(h.gen, h.bench);
    return d;
}

RECT chartPlot() { return {kPanelX + 44, kChartY + 30, kPanelR - 14, kChartY + kChartH - 26}; }

void drawChart(gp::Graphics& gr, const ChartData& d, double lo, double hi, int g0, int g1) {
    const RECT p = chartPlot();
    gr.SetSmoothingMode(gp::SmoothingModeNone);
    gp::Pen axis(gc(P_GRID), 1);
    for (int i = 0; i <= 2; ++i) {
        int y = p.top + (p.bottom - p.top) * i / 2;
        gr.DrawLine(&axis, (INT)p.left, y, (INT)p.right, y);
    }
    if (d.pts.empty()) return;
    auto X = [&](int gen) {
        return g1 == g0 ? (float)(p.left + p.right) / 2
                        : p.left + (float)(gen - g0) / (float)(g1 - g0) * (float)(p.right - p.left);
    };
    auto Y = [&](double v) { return p.bottom - (float)((v - lo) / (hi - lo)) * (float)(p.bottom - p.top); };
    gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    gp::Pen line(gc(P_BATTERY), 2);
    // Downsample to at most ~300 points so huge runs stay fast to draw.
    const size_t n = d.pts.size(), stride = std::max<size_t>(1, n / 300);
    std::vector<gp::PointF> pts;
    for (size_t i = 0; i < n; i += stride) pts.emplace_back(X(d.pts[i].first), Y(d.pts[i].second));
    if ((n - 1) % stride) pts.emplace_back(X(d.pts.back().first), Y(d.pts.back().second));
    if (pts.size() >= 2) gr.DrawLines(&line, pts.data(), (INT)pts.size());
    gp::SolidBrush dot(gc(P_BATTERY));
    gr.FillEllipse(&dot, pts.back().X - 3.5f, pts.back().Y - 3.5f, 7.0f, 7.0f);
}

void chartRange(const ChartData& d, double& lo, double& hi, int& g0, int& g1) {
    lo = 1e9; hi = -1e9; g0 = 0; g1 = 1;
    for (auto& p : d.pts) { lo = std::min(lo, p.second); hi = std::max(hi, p.second); }
    if (d.pts.empty()) { lo = 0; hi = 1; return; }
    double pad = std::max(0.25, (hi - lo) * 0.1);
    lo -= pad; hi += pad;
    g0 = d.pts.front().first;
    g1 = d.pts.back().first;
}

void drawShapes(gp::Graphics& gr, int w, int h, const ChartData& cd, const CodeView& cv) {
    gr.SetSmoothingMode(gp::SmoothingModeNone);
    gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    gp::SolidBrush bg(gc(P_BG));
    gr.FillRectangle(&bg, 0, 0, w, h);

    drawArena(gr, showcaseTab(g.tab) ? S.arena.get() : g.arena.get());

    prepGraphics(gr);
    for (auto& b : g.boxes)
        if (b.second == g.tab)
            fillRound(gr, P_BTN, (float)b.first.left, (float)b.first.top, (float)(b.first.right - b.first.left),
                      (float)(b.first.bottom - b.first.top), 6);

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
    } else if (g.tab == TAB_CODE) {
        const float top = kCodeY, h = (float)(kClientH - 12 - kCodeY);
        fillRound(gr, P_CARD, kPanelX, top, kPanelW, h, 6);
        if (cv.have) {
            gr.SetSmoothingMode(gp::SmoothingModeNone);
            gp::SolidBrush addB(gp::Color(40, 78, 224, 138)); // green tint on new lines
            const int vis = codeVisibleLines();
            for (int i = 0; i < vis && g.codeScroll + i < (int)cv.lines.size(); ++i)
                if (cv.added[g.codeScroll + i])
                    gr.FillRectangle(&addB, kPanelX + 4, kCodeY + 8 + i * kCodeLineH, kPanelW - 16, kCodeLineH);
            if ((int)cv.lines.size() > vis) { // scrollbar
                prepGraphics(gr);
                const float trackY = top + 8, trackH = h - 16;
                const float thumbH = std::max(24.0f, trackH * vis / (float)cv.lines.size());
                const float thumbY = trackY + (trackH - thumbH) * g.codeScroll /
                                                  (float)std::max(1, (int)cv.lines.size() - vis);
                fillRound(gr, P_BTN, kPanelR - 8.0f, trackY, 4, trackH, 2);
                fillRound(gr, P_MUTED, kPanelR - 8.0f, thumbY, 4, thumbH, 2, 140);
            }
        }
    } else if (g.tab == TAB_EVOLVE) {
        fillRound(gr, P_CARD, kPanelX, kStatsY, kPanelW, kStatsH, 6);
        fillRound(gr, P_CARD, kPanelX, kChartY, kPanelW, kChartH, 6);
        fillRound(gr, P_CARD, kPanelX, kEventsY, kPanelW, kEventsH, 6);
        double lo, hi;
        int g0, g1;
        chartRange(cd, lo, hi, g0, g1);
        drawChart(gr, cd, lo, hi, g0, g1);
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

void drawText(HDC hdc, const ChartData& cd, const CodeView& cv) {
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(hdc, g.fontUi);
    auto put = [&](HFONT f, uint32_t col, RECT rc, const std::string& s, UINT fmt) {
        SelectObject(hdc, f);
        SetTextColor(hdc, cr(col));
        DrawTextA(hdc, s.c_str(), -1, &rc, fmt | DT_NOPREFIX);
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
            const auto pts = scoreBattle(a, g.settings.weights);
            const auto rk = a.ranks();
            for (int i = 0; i < 4; ++i) {
                const Robot& r = a.robots()[i];
                const RECT c = cardRect(i);
                const float op = r.alive ? 1.0f : 0.45f;
                const uint32_t nameCol = fade(P_BOT[i], P_CARD, op), mutedCol = fade(P_MUTED, P_CARD, op);
                const int loadLeft = c.right - 10 - kLoadW;
                std::string name = std::to_string(i + 1) + " " + g.slots[i].name;
                SelectObject(hdc, g.fontBold);
                SIZE sz = {};
                GetTextExtentPoint32A(hdc, name.c_str(), (int)name.size(), &sz);
                int nameRight = std::min((int)c.left + 10 + (int)sz.cx, loadLeft - 80);
                put(g.fontBold, nameCol, {c.left + 10, c.top + 8, nameRight, c.top + 30}, name, line);
                std::string status;
                if (a.over()) status = "place " + std::to_string(rk[i]) + ", " + fmtNum(pts[i], 1) + " pts";
                else if (!r.alive) status = "destroyed";
                else {
                    status = "E " + std::to_string(r.energy);
                    int k = (int)r.act.kind;
                    if (a.tickCount() > 0) {
                        status += std::string("  ") + kActNames[k];
                        bool canFail = k == (int)ActKind::Move || k == (int)ActKind::Attack || k == (int)ActKind::Refuel;
                        if (canFail && !r.ok) status += " (failed)";
                    }
                }
                put(g.fontSmall, a.over() ? P_TEXT : mutedCol, {nameRight + 8, c.top + 8, loadLeft - 6, c.top + 30},
                    status, line);
                char l1[128], l2[128];
                std::snprintf(l1, sizeof l1, "Pos (%d,%d) %s     Kills %d     Damage %d", r.x, r.y, kDirNames[r.dir],
                              r.kills, r.damageDealt);
                std::snprintf(l2, sizeof l2, "Refuels %d     Hits taken %d     Strikes %d", r.refuels,
                              r.damageTaken / std::max(1, a.rules().attackDamage), r.strikes);
                put(g.fontSmall, mutedCol, {c.left + 10, c.top + 52, c.right - 10, c.top + 70}, l1, line);
                put(g.fontSmall, mutedCol, {c.left + 10, c.top + 72, c.right - 10, c.top + 90}, l2, line);
            }
            std::string tickTxt = "tick " + std::to_string(a.tickCount()) +
                                  (a.over() ? "   finished" : "   " + std::to_string(a.batteryList().size()) + " batteries");
            put(g.fontSmall, P_TEXT, {kPanelX, cardRect(3).bottom + 8, kPanelR, cardRect(3).bottom + 26}, tickTxt, line);
            put(g.fontSmall, P_MUTED, {kPanelX, cardRect(3).bottom + 30, kPanelR, kClientH - 8},
                "Points use the Scoring tab weights. Random picks a new seed and restarts (and a new maze when the "
                "map is a maze). Save Replay writes a file for viewer/replay.html.",
                DT_WORDBREAK);
        }
    } else if (g.tab == TAB_EVOLVE) {
        std::lock_guard<std::mutex> lk(E.mx);
        const bool haveRun = (bool)E.ev;
        std::string title = haveRun ? "Run: " + fs::path(E.dir).filename().string() + "  (seed " +
                                          std::to_string(E.settings.seed) +
                                          (E.settings.rules.map == MAP_MAZE
                                               ? (E.settings.rules.mapSeed ? ", fixed maze" : ", mazes")
                                               : "") + ")"
                                    : "No run loaded";
        put(g.fontBold, P_TEXT, {kPanelX, 50, kPanelR, 74}, title, line);
        put(g.fontUi, P_MUTED, {kPanelX, kERow2, kPanelX + 40, kERow2 + kRowH}, "Seed", line);
        put(g.fontUi, P_MUTED, {kPanelX + 256, kERow2, kPanelX + 316, kERow2 + kRowH}, "Threads", line);
        put(g.fontUi, P_MUTED, {kPanelX, kBRowSpeed, kSpeedX - 6, kBRowSpeed + kRowH}, "Speed", line);

        // stats
        const int x = kPanelX + 12, r = kPanelR - 12;
        int y = kStatsY + 8;
        auto stat = [&](const std::string& s, uint32_t col = P_MUTED) {
            put(g.fontSmall, col, {x, y, r, y + 18}, s, line);
            y += 19;
        };
        std::string status = E.running ? (E.stopReq ? "stopping after this generation..." : "running") : "stopped";
        stat("Generation " + std::to_string(E.nextGen) + "   " + status +
                 (E.running ? "   " + fmtNum(E.gps, 1) + " gen/s" : ""),
             P_TEXT);
        if (E.hasChamp) {
            const Genome& c = E.champ;
            std::string born = c.parent < 0 ? "starting script"
                               : c.origin == Tier::Prune
                                   ? "pruned from #" + std::to_string(c.parent) + ", generation " + std::to_string(c.born)
                                   : std::string(tierName(c.origin)) + " child of #" + std::to_string(c.parent) +
                                         ", generation " + std::to_string(c.born);
            stat("Champion #" + std::to_string(c.id) + " (" + born + "), " +
                 std::to_string(countStatements(c.ast)) + " statements");
        } else stat("Champion: none yet");
        stat("Takeovers " + std::to_string(E.takeovers) + ":  micro " + std::to_string(E.tierWins[1]) + ",  local " +
             std::to_string(E.tierWins[2]) + ",  macro " + std::to_string(E.tierWins[3]) + "   rejected " +
             std::to_string(E.rejected) + ",  prunes " + std::to_string(E.prunes));
        stat((E.lastBench >= 0 ? "Benchmark " + fmtNum(E.lastBench) + " at gen " + std::to_string(E.lastBenchGen)
                               : std::string("Benchmark: not measured yet")) +
             (E.lastOutsider >= 0 ? "   Outsider " + fmtNum(E.lastOutsider) + " pts/round" : ""));
        stat(haveRun ? "Folder: " + E.dir : "Use New run, Resume run, or just press Auto-run.");

        // chart labels
        put(g.fontSmall, P_TEXT, {kPanelX + 12, kChartY + 6, kPanelR - 12, kChartY + 24},
            "Benchmark vs hunter, scavenger, camper (pts/round)", line);
        const RECT p = chartPlot();
        double lo, hi;
        int g0, g1;
        {
            ChartData tmp = cd;
            chartRange(tmp, lo, hi, g0, g1);
        }
        if (cd.pts.empty()) {
            int every = haveRun ? E.settings.benchEvery : g.settings.benchEvery;
            put(g.fontSmall, P_MUTED, p, every > 0 ? "measured every " + std::to_string(every) + " generations"
                                                   : "benchmark is off (Scoring tab: Bench every)",
                line | DT_CENTER);
        } else {
            put(g.fontSmall, P_MUTED, {kPanelX + 4, p.top - 9, p.left - 4, p.top + 9}, fmtNum(hi, 1), line | DT_RIGHT);
            put(g.fontSmall, P_MUTED, {kPanelX + 4, p.bottom - 9, p.left - 4, p.bottom + 9}, fmtNum(lo, 1),
                line | DT_RIGHT);
            put(g.fontSmall, P_MUTED, {p.left, p.bottom + 4, p.left + 120, p.bottom + 22}, "gen " + std::to_string(g0), line);
            put(g.fontSmall, P_MUTED, {p.right - 120, p.bottom + 4, p.right, p.bottom + 22}, "gen " + std::to_string(g1),
                line | DT_RIGHT);
        }

        // events
        put(g.fontSmall, P_TEXT, {kPanelX + 12, kEventsY + 6, kPanelR - 12, kEventsY + 24}, "Recent events", line);
        int ey = kEventsY + 26;
        const int shown = std::min<int>(4, (int)E.events.size());
        for (int i = (int)E.events.size() - shown; i < (int)E.events.size(); ++i) {
            put(g.fontSmall, P_MUTED, {kPanelX + 12, ey, kPanelR - 12, ey + 18}, E.events[i], line);
            ey += 18;
        }

        // showcase legend
        if (S.arena) {
            std::string st = "Showcase: generation " + std::to_string(S.gen) + ", round " + std::to_string(S.round + 1) +
                             ", tick " + std::to_string(S.arena->tickCount()) + (S.arena->over() ? ", finished" : "");
            put(g.fontSmall, P_TEXT, {kPanelX, kShowY, kPanelR, kShowY + 20}, st, line);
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
            put(g.fontSmall, P_MUTED, {kPanelX, kShowY, kPanelR, kShowY + 40},
                "Battles from the newest generation play in the arena while evolution runs.", DT_WORDBREAK);
        }
    } else if (g.tab == TAB_CODE) {
        if (!cv.have) {
            put(g.fontBold, P_TEXT, {kPanelX, 50, kPanelR, 74}, "No champion yet", line);
            put(g.fontSmall, P_MUTED, {kPanelX, kCodeHeadY, kPanelR, kCodeY - 4},
                "Start or resume a run on the Evolve tab. The champion's script appears here and updates live "
                "while Auto-run is on.",
                DT_WORDBREAK);
        } else {
            const ChampEntry& c = cv.cur;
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

            // code lines: gutter with line numbers, then coloured tokens
            SelectObject(hdc, g.fontMono);
            const int vis = codeVisibleLines();
            const int right = kPanelR - 14;
            for (int i = 0; i < vis && g.codeScroll + i < (int)cv.lines.size(); ++i) {
                const int ln = g.codeScroll + i;
                const int y = kCodeY + 8 + i * kCodeLineH;
                const bool isNew = cv.added[ln] != 0;
                SetTextColor(hdc, cr(isNew ? 0x4ee08a : fade(P_MUTED, P_CARD, 0.6f)));
                std::string num = (isNew ? "+" : " ") + std::to_string(ln + 1);
                RECT gr2 = {kPanelX + 4, y, kPanelX + kCodeGutter - 8, y + kCodeLineH};
                DrawTextA(hdc, num.c_str(), -1, &gr2, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

                const std::string& t = cv.lines[ln];
                int x = kPanelX + kCodeGutter;
                size_t k = 0;
                while (k < t.size() && x < right) {
                    size_t start = k;
                    std::string tok;
                    uint32_t col = P_MUTED;
                    unsigned char ch = (unsigned char)t[k];
                    if (std::isalnum(ch) || ch == '_') {
                        while (k < t.size() && (std::isalnum((unsigned char)t[k]) || t[k] == '_')) ++k;
                        tok = t.substr(start, k - start);
                        col = tokenColor(tok);
                    } else {
                        ++k;
                        tok = t.substr(start, 1);
                        col = ch == ' ' ? P_TEXT : P_MUTED;
                    }
                    SIZE sz = {};
                    GetTextExtentPoint32A(hdc, tok.c_str(), (int)tok.size(), &sz);
                    if (x + sz.cx > right) { // clip long lines with an ellipsis
                        SetTextColor(hdc, cr(P_MUTED));
                        TextOutA(hdc, x, y, "...", 3);
                        break;
                    }
                    SetTextColor(hdc, cr(col));
                    TextOutA(hdc, x, y, tok.c_str(), (int)tok.size());
                    x += sz.cx;
                }
            }
        }
    } else { // scoring
        put(g.fontBold, P_TEXT, {kPanelX, 50, kPanelR, 74}, "Scoring, selection and arena rules", line);
        for (auto& sec : kSections) {
            int y = sec.row < 0 ? 80 : sectionY(sec.row);
            put(g.fontSmall, P_TEXT, {kPanelX, y, kPanelR, y + 20}, sec.title, line);
        }
        for (auto& f : kFields) put(g.fontSmall, P_MUTED, fieldLabelRect(f), f.label, line);
        put(g.fontSmall, P_TEXT, {kPanelX, kSButtonsY + 34, kPanelR, kSButtonsY + 52}, g.scoringStatus,
            line);
        put(g.fontSmall, P_MUTED, {kPanelX, kSButtonsY + 52, kPanelR, kSButtonsY + 70},
            "0 turns a feature off. Map seed 0 = a new maze every battle.", line);
    }
    SelectObject(hdc, oldFont);
}

bool isActiveButton(int id) {
    if (id >= ID_TAB_0 && id <= ID_TAB_LAST) return id - ID_TAB_0 == g.tab;
    if (id >= ID_BTN_SPEED_0 && id <= ID_BTN_SPEED_4) return id - ID_BTN_SPEED_0 == g.speedIdx;
    if (id == ID_CODE_LATEST) return g.codeIndex < 0;
    return false;
}

void drawButton(const DRAWITEMSTRUCT* di) {
    const int id = (int)di->CtlID;
    const RECT rc = di->rcItem;
    const bool pressed = (di->itemState & ODS_SELECTED) != 0;
    const bool toggle = (id >= ID_TAB_0 && id <= ID_TAB_LAST) || (id >= ID_BTN_SPEED_0 && id <= ID_BTN_SPEED_4) ||
                        id == ID_CODE_LATEST;
    const bool active = isActiveButton(id);
    const bool onCard = id >= ID_BTN_LOAD_0 && id <= ID_BTN_LOAD_3;
    const bool go = id == ID_EV_AUTO && E.running;
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    uint32_t fill = go ? P_GO : (pressed || active) ? P_BTN_HI : P_BTN;
    {
        gp::Graphics gr(di->hDC);
        gr.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::SolidBrush back(gc(onCard ? P_CARD : P_BG));
        gr.FillRectangle(&back, (INT)rc.left, (INT)rc.top, w, h);
        prepGraphics(gr);
        fillRound(gr, fill, (float)rc.left, (float)rc.top, (float)w, (float)h, 6);
    }
    std::string text = getText(di->hwndItem);
    if (id == ID_EV_AUTO) text = E.running ? (E.stopReq ? "Stopping..." : "Stop") : "Auto-run";
    if (id == ID_BTN_MAP)
        text = g.settings.rules.map == MAP_MAZE
                   ? (g.settings.rules.mapSeed ? "Map: fixed maze" : "Map: maze (from seed)")
                   : "Map: open";
    if (id == ID_EV_FROM)
        text = "Start: " + (g.startMode == 1 ? std::string("all 4 battle bots")
                            : g.startMode == 2 ? fileStem(g.startFile) + ".gb" : g.slots[0].name);
    SetBkMode(di->hDC, TRANSPARENT);
    SetTextColor(di->hDC, cr(toggle && !active ? P_MUTED : P_TEXT));
    HGDIOBJ of = SelectObject(di->hDC, onCard ? g.fontSmall : g.fontUi);
    RECT tr = rc;
    DrawTextA(di->hDC, text.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(di->hDC, of);
}

void useDarkTitleBar(HWND hwnd) {
    using SetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE m = LoadLibraryA("dwmapi.dll")) {
        auto fn = reinterpret_cast<SetAttr>(reinterpret_cast<void*>(GetProcAddress(m, "DwmSetWindowAttribute")));
        BOOL on = TRUE;
        if (fn) fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &on, sizeof on);
    }
}

// ---------------------------------------------------------------- window
HWND makeBtn(HWND parent, const char* text, int x, int y, int w, int h, int id, int tab) {
    HWND b = CreateWindowA("BUTTON", text, WS_CHILD | BS_OWNERDRAW, x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr,
                           nullptr);
    SendMessageA(b, WM_SETFONT, (WPARAM)g.fontUi, TRUE);
    g.ctls.push_back({b, tab});
    return b;
}

// Borderless edit centred in a rounded box that the window paints.
HWND makeEdit(HWND parent, const char* text, RECT box, int id, int tab, bool numeric) {
    const int eh = 16; // text height; centred in the painted box (same as before for 28 px boxes)
    HWND e = CreateWindowExA(0, "EDIT", text, WS_CHILD | ES_AUTOHSCROLL | (numeric ? ES_NUMBER : 0), box.left + 8,
                             box.top + (box.bottom - box.top - eh) / 2, box.right - box.left - 16, eh, parent,
                             (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageA(e, WM_SETFONT, (WPARAM)g.fontUi, TRUE);
    g.ctls.push_back({e, tab});
    g.boxes.push_back({box, tab});
    return e;
}

void createControls(HWND hwnd) {
    const int tabW = (kPanelW - 8 * (kTabCount - 1)) / kTabCount;
    const char* tabNames[kTabCount] = {"Battle", "Evolve", "Code", "Scoring"};
    for (int i = 0; i < kTabCount; ++i) makeBtn(hwnd, tabNames[i], kPanelX + i * (tabW + 8), kTabsY, tabW, kTabH, ID_TAB_0 + i, -1);

    // battle
    g.btnPlay = makeBtn(hwnd, "Play", kPanelX, kBRowButtons, 80, 30, ID_BTN_PLAY, TAB_BATTLE);
    makeBtn(hwnd, "Step", kPanelX + 88, kBRowButtons, 64, 30, ID_BTN_STEP, TAB_BATTLE);
    makeBtn(hwnd, "Reset", kPanelX + 160, kBRowButtons, 70, 30, ID_BTN_RESET, TAB_BATTLE);
    makeBtn(hwnd, "Save Replay", kPanelX + 238, kBRowButtons, kPanelW - 238, 30, ID_BTN_REPLAY, TAB_BATTLE);
    g.editSeed = makeEdit(hwnd, "1", {kPanelX + 44, kBRowSeed, kPanelX + 154, kBRowSeed + kRowH}, ID_EDIT_SEED,
                          TAB_BATTLE, true);
    makeBtn(hwnd, "Random", kPanelX + 162, kBRowSeed, 76, kRowH, ID_BTN_RANDOM, TAB_BATTLE);
    g.btnMap = makeBtn(hwnd, "Map", kPanelX + 246, kBRowSeed, kPanelW - 246, kRowH, ID_BTN_MAP, TAB_BATTLE);
    for (int i = 0; i < 5; ++i)
        g.speedBtns[i] = makeBtn(hwnd, kSpeedNames[i], kSpeedX + i * (kSpeedW + kSpeedGap), kBRowSpeed, kSpeedW, kRowH,
                                 ID_BTN_SPEED_0 + i, -2);
    for (int i = 0; i < 4; ++i) {
        RECT c = cardRect(i);
        makeBtn(hwnd, "Load .gb", c.right - 10 - kLoadW, c.top + 8, kLoadW, kLoadH, ID_BTN_LOAD_0 + i, TAB_BATTLE);
    }

    // evolve
    makeBtn(hwnd, "New run", kPanelX, kERow1, 100, 30, ID_EV_NEW, TAB_EVOLVE);
    makeBtn(hwnd, "Resume run...", kPanelX + 108, kERow1, 120, 30, ID_EV_RESUME, TAB_EVOLVE);
    g.evFrom = makeBtn(hwnd, "Start from...", kPanelX + 236, kERow1, kPanelW - 236, 30, ID_EV_FROM, TAB_EVOLVE);
    g.evSeed = makeEdit(hwnd, "", {kPanelX + 44, kERow2, kPanelX + 154, kERow2 + kRowH}, ID_EV_SEED, TAB_EVOLVE, true);
    makeBtn(hwnd, "Random", kPanelX + 162, kERow2, 76, kRowH, ID_EV_RANDOM, TAB_EVOLVE);
    g.evThreads = makeEdit(hwnd, std::to_string(defaultThreads()).c_str(),
                           {kPanelX + 318, kERow2, kPanelX + 378, kERow2 + kRowH}, ID_EV_THREADS, TAB_EVOLVE, true);
    g.evAuto = makeBtn(hwnd, "Auto-run", kPanelX, kERow3, 120, 32, ID_EV_AUTO, TAB_EVOLVE);
    makeBtn(hwnd, "Step 1 gen", kPanelX + 128, kERow3, 90, 32, ID_EV_STEP, TAB_EVOLVE);
    makeBtn(hwnd, "Watch gen", kPanelX + 226, kERow3, 90, 32, ID_EV_WATCH, TAB_EVOLVE);
    makeBtn(hwnd, "Champ > Battle", kPanelX + 324, kERow3, kPanelW - 324, 32, ID_EV_CHAMP, TAB_EVOLVE);

    // code
    {
        const int cw = (kPanelW - 24) / 4;
        const char* names[4] = {"< Older", "Newer >", "Latest", "Save .gb"};
        for (int i = 0; i < 4; ++i)
            makeBtn(hwnd, names[i], kPanelX + i * (cw + 8), kERow1, cw, 30, ID_CODE_OLDER + i, TAB_CODE);
    }

    // scoring
    for (int i = 0; i < kFieldCount; ++i)
        kFields[i].edit = makeEdit(hwnd, "", fieldEditRect(kFields[i]), ID_SC_FIELD_0 + i, TAB_SCORING, false);
    const int bw = (kPanelW - 24) / 4;
    const char* names[4] = {"Apply", "Defaults", "Load .cfg", "Save .cfg"};
    for (int i = 0; i < 4; ++i)
        makeBtn(hwnd, names[i], kPanelX + i * (bw + 8), kSButtonsY, bw, 30, ID_SC_APPLY + i, TAB_SCORING);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g.hwnd = hwnd;
            g.fontUi = CreateFontA(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g.fontBold = CreateFontA(-15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g.fontSmall = CreateFontA(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g.fontMono = CreateFontA(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                                     FIXED_PITCH, "Consolas");
            g.brushBtn = CreateSolidBrush(cr(P_BTN));
            char exe[MAX_PATH] = {};
            GetModuleFileNameA(nullptr, exe, MAX_PATH);
            g.exeDir = fs::path(exe).parent_path().string();

            createControls(hwnd);
            for (int i = 0; i < 4; ++i) {
                CompileError err;
                g.slots[i].source = kDefaultScripts[i];
                compile(kDefaultScripts[i], g.slots[i].prog, err);
                g.slots[i].name = kDefaultNames[i];
            }
            loadFieldsFrom(g.settings);
            applySpeed(1);
            showTab(TAB_BATTLE);
            resetMatch();
            return 0;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id >= ID_TAB_0 && id <= ID_TAB_LAST) showTab(id - ID_TAB_0);
            // battle
            else if (id == ID_BTN_PLAY) {
                if (g.arena && g.arena->over()) resetMatch();
                setRunning(!g.running);
            } else if (id == ID_BTN_STEP) { setRunning(false); stepMatch(1); }
            else if (id == ID_BTN_RESET) resetMatch();
            else if (id == ID_BTN_MAP) toggleMap();
            else if (id == ID_BTN_RANDOM) {
                SetWindowTextA(g.editSeed, std::to_string(makeRandomSeed()).c_str());
                resetMatch();
            } else if (id == ID_BTN_REPLAY) saveReplayDialog();
            else if (id >= ID_BTN_SPEED_0 && id <= ID_BTN_SPEED_4) applySpeed(id - ID_BTN_SPEED_0);
            else if (id >= ID_BTN_LOAD_0 && id <= ID_BTN_LOAD_3) loadBotFromDialog(id - ID_BTN_LOAD_0);
            // evolve
            else if (id == ID_EV_NEW) newRun();
            else if (id == ID_EV_RESUME) resumeRun();
            else if (id == ID_EV_FROM) chooseStart();
            else if (id == ID_EV_RANDOM) {
                if (!E.running) SetWindowTextA(g.evSeed, std::to_string(makeRandomSeed()).c_str());
            } else if (id == ID_EV_AUTO) {
                if (E.running) stopWorker();
                else if (E.ev || newRun()) startWorker(-1);
            } else if (id == ID_EV_STEP) {
                if (!E.running && (E.ev || newRun())) startWorker(1);
            } else if (id == ID_EV_WATCH) watchGeneration();
            else if (id == ID_EV_CHAMP) championToBattle();
            // code
            else if (id >= ID_CODE_OLDER && id <= ID_CODE_LATEST) codeNavigate(id);
            else if (id == ID_CODE_SAVE) codeSave();
            // scoring
            else if (id == ID_SC_APPLY) applyScoring();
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
                        loadFieldsFrom(s);
                        g.scoringStatus = "Loaded " + fileStem(path) + ".cfg. Press Apply to use it.";
                    } else g.scoringStatus = "Not loaded. " + err;
                    invalidatePanel();
                }
            } else if (id == ID_SC_SAVE) {
                EvolveSettings s;
                std::string err, path = "scoring.cfg";
                if (!readFields(s, err)) g.scoringStatus = "Not saved. " + err;
                else if (pickFile(true, "Settings (*.cfg)\0*.cfg\0All Files (*.*)\0*.*\0", "cfg", path)) {
                    std::ofstream(path, std::ios::binary) << settingsText(s);
                    g.scoringStatus = "Saved " + fileStem(path) + ".cfg.";
                }
                invalidatePanel();
            }
            return 0;
        }

        case WM_APP_EVO:
            E.posted = false;
            if (!E.running && E.th.joinable()) E.th.join();
            InvalidateRect(g.evAuto, nullptr, FALSE);
            if (g.tab == TAB_EVOLVE || g.tab == TAB_CODE) invalidatePanel();
            return 0;

        case WM_MOUSEWHEEL:
            if (g.tab == TAB_CODE) {
                const int notches = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
                g.codeScroll -= notches * 3;
                if (g.codeScroll < 0) g.codeScroll = 0; // the upper bound is applied when painting
                invalidatePanel();
                return 0;
            }
            break;

        case WM_DRAWITEM:
            drawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
            return TRUE;

        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, cr(P_TEXT));
            SetBkColor(dc, cr(P_BTN));
            return (LRESULT)g.brushBtn;
        }

        case WM_TIMER:
            if (wp == kBattleTimer) stepMatch(g.ticksPerFrame);
            else if (wp == kShowTimer && showcaseTab(g.tab)) showcaseTick();
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            HDC memDC = CreateCompatibleDC(hdc);
            HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ oldBmp = SelectObject(memDC, memBmp);
            const ChartData cd = g.tab == TAB_EVOLVE ? chartData() : ChartData();
            const CodeView cv = g.tab == TAB_CODE ? codeView() : CodeView();
            if (g.tab == TAB_CODE) clampCodeScroll(cv);
            {
                gp::Graphics gr(memDC);
                drawShapes(gr, w, h, cd, cv);
            }
            drawText(memDC, cd, cv);
            BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
            SelectObject(memDC, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDC);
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
            if (E.th.joinable()) { E.stopReq = true; E.th.join(); }
            DeleteObject(g.fontUi);
            DeleteObject(g.fontBold);
            DeleteObject(g.fontSmall);
            DeleteObject(g.fontMono);
            DeleteObject(g.brushBtn);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow) {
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

    RECT wr = {0, 0, kClientW, kClientH};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&wr, style, FALSE);
    HWND hwnd = CreateWindowA(wc.lpszClassName, "GridBots", style, CW_USEDEFAULT, CW_USEDEFAULT,
                              wr.right - wr.left, wr.bottom - wr.top, nullptr, nullptr, hInst, nullptr);
    useDarkTitleBar(hwnd);
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    gBg.bmp.reset(); // GDI+ objects must go before GDI+ shuts down
    gp::GdiplusShutdown(gdipToken);
    return 0;
}
