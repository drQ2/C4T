// C4Trainer - controller-first trainer for Crash Bandicoot 4: It's About Time.
// Front end for the C4Access UE4SS mod: writes trainer_state.json (live, with heartbeat) / commands.txt,
// reads status.txt. Nothing is saved between sessions: every launch starts with all cheats off.
// Native Win32 + GDI+, static CRT (runs on Windows and under Proton, e.g. via CheatDeck). No hotkeys.
//
// Two pages: Cheats (every option on one screen, three columns) and Hidden gems (where each level's hidden gem is,
// from FluffyCobra's Steam guides; data in C4Trainer_gems next to the exe).
// Controls (only while this window is in front). The guide bar at the bottom follows the input in use.
//   LB / RB  (Q / E, or click the tabs)   switch page
//   Cheats:  d-pad moves between options (up/down in a column, left/right between columns); A flips a toggle,
//            presses a button, or starts / finishes editing a value (left/right change it); X sets a value that
//            has a Set button. Keyboard: arrows, Enter/Space = A, X = X, Tab = next section. Mouse: click.
//   Gems:    up/down level, left/right picture, A = Normal / N.Verted. Mouse: click a level, the arrows, the switch.
// UI text is ASCII only (Proton fonts).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <xinput.h>
#include <string>
#include <vector>
#include <map>
#include <functional>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cmath>
namespace Gdiplus { using std::min; using std::max; }
#include <objidl.h>
#include <gdiplus.h>
using namespace Gdiplus;

// ---------------------------------------------------------------------------------------------
// Session state sent to the mod (keys/defaults must match src/C4Access/Scripts/config.lua)
// ---------------------------------------------------------------------------------------------
struct Settings {
    bool deaths_freeze = false;
    bool tt_freeze = false;
    int crate1_bonus = 1, crate2_bonus = 2, crate3_bonus = 3;
    bool inf_double_jump = false;
    bool invincible = false;
    int mask_lock = -1;
    bool crate_locator = false;
    int game_speed = 100;           // percent
    int jump_boost = 100;           // percent jump height
    int run_speed = 100;            // percent
    bool trainer_focus = false;     // this window is in front (the mod pauses the game)
    bool pause_in_trainer = true;
};

static Settings g_set;
static std::wstring g_modDir;
static DWORD g_gamePid = 0;
static std::map<std::string, std::string> g_status;
static std::string g_lastTick;
static ULONGLONG g_lastTickChange = 0;
static std::vector<std::string> g_cmdLines;
static unsigned long long g_lastSeq = 0;

static int g_deathsTarget = 0;
static int g_ttSeconds = 30;
static int g_maskLevel = 1;
static std::wstring g_toast;
static ULONGLONG g_toastAt = 0;
static bool g_editing = false;      // A pressed on a value: left/right now change it (A again = done)
static bool g_padMode = false;      // last input came from a controller (guide bar shows pad buttons, else keys + mouse)

// ---------------------------------------------------------------------------------------------
// Files / IPC
// ---------------------------------------------------------------------------------------------
static bool ReadAll(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    out.clear();
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0) out.append(buf, n);
    CloseHandle(h);
    return true;
}

static bool WriteAtomic(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    BOOL ok = WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

// Trainer-only options (not sent to the mod), kept in C4Trainer.ini next to the exe.
// Handheld mode: borderless window at a fixed resolution, so Steam Game Mode shows it sharp instead of
// upscaling a small window. 0 = off (normal window sized to the screen).
struct Res { int w, h; };
static const Res kHandheld[] = { { 0, 0 }, { 1280, 720 }, { 1280, 800 }, { 1600, 900 }, { 1920, 1080 },
                                 { 1920, 1200 }, { 2560, 1440 }, { 2560, 1600 }, { 3840, 2160 } };
static const int kHandheldN = (int)(sizeof(kHandheld) / sizeof(kHandheld[0]));
static int g_handheld = 0;
static void ApplyWindowMode();

static std::wstring IniPath() {
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    std::wstring p(exe);
    return p.substr(0, p.find_last_of(L"\\/") + 1) + L"C4Trainer.ini";
}
static void LoadTrainerIni() {
    std::string t;
    if (!ReadAll(IniPath(), t)) return;
    t = "\n" + t;
    int w = 0, h = 0;
    size_t p = t.find("\nhandheld=");   // the line, not the comment above it
    if (p != std::string::npos && sscanf_s(t.c_str() + p + 10, "%dx%d", &w, &h) == 2)
        for (int i = 1; i < kHandheldN; i++) if (kHandheld[i].w == w && kHandheld[i].h == h) g_handheld = i;
}
static void SaveTrainerIni() {
    std::string s = "; C4 Trainer window options (handheld=off or WIDTHxHEIGHT)\r\nhandheld=";
    s += g_handheld ? std::to_string(kHandheld[g_handheld].w) + "x" + std::to_string(kHandheld[g_handheld].h) : "off";
    WriteAtomic(IniPath(), s + "\r\n");
}

// "beat" changes every second so the mod can tell the trainer is alive; the file is deleted on exit.
static unsigned g_beat = 0;
static std::wstring StatePath() { return g_modDir + L"trainer_state.json"; }

static bool SaveSettings() {
    if (g_modDir.empty()) return false;
    auto tf = [](bool v) { return v ? "true" : "false"; };
    char buf[2048];
    snprintf(buf, sizeof(buf),
             "{\n  \"beat\": %u,\n  \"deaths_freeze\": %s,\n  \"tt_freeze\": %s,\n  \"crate1_bonus\": %d,\n  \"crate2_bonus\": %d,\n"
             "  \"crate3_bonus\": %d,\n  \"inf_double_jump\": %s,\n  \"invincible\": %s,\n  \"mask_lock\": %d,\n"
             "  \"crate_locator\": %s,\n  \"game_speed\": %d,\n  \"jump_boost\": %d,\n"
             "  \"run_speed\": %d,\n  \"trainer_focus\": %s,\n  \"pause_in_trainer\": %s\n}\n",
             g_beat, tf(g_set.deaths_freeze), tf(g_set.tt_freeze),
             g_set.crate1_bonus, g_set.crate2_bonus, g_set.crate3_bonus,
             tf(g_set.inf_double_jump), tf(g_set.invincible), g_set.mask_lock, tf(g_set.crate_locator),
             g_set.game_speed, g_set.jump_boost, g_set.run_speed,
             tf(g_set.trainer_focus), tf(g_set.pause_in_trainer));
    return WriteAtomic(StatePath(), buf);
}

static bool SendCommand(const std::string& cmd) {
    if (g_modDir.empty()) return false;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    unsigned long long seq = ((((unsigned long long)ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / 10000ULL;
    if (seq <= g_lastSeq) seq = g_lastSeq + 1;
    g_lastSeq = seq;
    g_cmdLines.push_back(std::to_string(seq) + "|" + cmd);
    if (g_cmdLines.size() > 30) g_cmdLines.erase(g_cmdLines.begin());
    std::string all;
    for (auto& l : g_cmdLines) all += l + "\n";
    return WriteAtomic(g_modDir + L"commands.txt", all);
}

static void ReadStatus() {
    g_status.clear();
    if (g_modDir.empty()) return;
    std::string t;
    if (!ReadAll(g_modDir + L"status.txt", t)) return;
    size_t p = 0;
    while (p < t.size()) {
        size_t e = t.find('\n', p);
        if (e == std::string::npos) e = t.size();
        std::string line = t.substr(p, e - p);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq != std::string::npos) g_status[line.substr(0, eq)] = line.substr(eq + 1);
        p = e + 1;
    }
    std::string tick = g_status["tick"];
    if (tick != g_lastTick) { g_lastTick = tick; g_lastTickChange = GetTickCount64(); }
}

static bool ModAlive() { return !g_lastTick.empty() && GetTickCount64() - g_lastTickChange < 3000; }
static std::string St(const char* k) { auto it = g_status.find(k); return it == g_status.end() ? std::string() : it->second; }
static bool InLevel() { return ModAlive() && St("in_level") == "1"; }
// Feature availability reported by the mod ("cap_<name>=1"). Unknown (old mod) = available.
static bool Cap(const char* name) { std::string v = St((std::string("cap_") + name).c_str()); return v.empty() || v == "1"; }

static void FindGame() {
    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, L"CrashBandicoot4.exe") == 0) { pid = pe.th32ProcessID; break; }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    if (pid == 0) { g_gamePid = 0; return; }
    if (pid == g_gamePid && !g_modDir.empty()) return;
    g_gamePid = pid;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return;
    wchar_t path[MAX_PATH * 2];
    DWORD len = MAX_PATH * 2;
    if (QueryFullProcessImageNameW(h, 0, path, &len)) {
        std::wstring p(path, len);
        size_t s = p.find_last_of(L"\\/");
        std::wstring dir = (s == std::wstring::npos) ? L"" : p.substr(0, s + 1);
        std::wstring mod = dir + L"ue4ss\\Mods\\C4Access\\";
        if (GetFileAttributesW(mod.c_str()) != INVALID_FILE_ATTRIBUTES) {
            g_modDir = mod;
            SaveSettings();
        }
    }
    CloseHandle(h);
}

// ---------------------------------------------------------------------------------------------
// Options
// ---------------------------------------------------------------------------------------------
enum Icon { IC_CLOCK, IC_SKULL, IC_CRASH, IC_SPEED, IC_CRATE, IC_SLIDERS, IC_MASK, IC_FLAG };
enum Kind { K_TOGGLE, K_VALUE, K_BUTTON, K_INFO };

struct Row {
    Kind kind;
    const wchar_t* label;
    std::function<std::wstring()> hint;       // shown in the footer while selected
    const char* cap;                          // capability reported by the mod (nullptr = always)
    std::function<bool()> isOn;               // toggles
    std::function<std::wstring()> value;      // value / info / button text
    std::function<void(int)> adjust;          // left/right
    std::function<void()> activate;           // A / Enter / tap
};
struct Section { const wchar_t* name; int icon; int column; std::vector<Row> rows; };

static std::vector<Section> g_secs;
struct Ref { int s, r; };
static std::vector<Ref> g_flat;   // every row in reading order (column by column)
static int g_sel = 0;

static void Toast(const std::wstring& s) { g_toast = s; g_toastAt = GetTickCount64(); }
static void Flip(bool& v, const wchar_t* name) {
    v = !v;
    SaveSettings();
    Toast(std::wstring(name) + (v ? L": on" : L": off"));
}
static std::wstring Num(int v) { return std::to_wstring(v); }
static std::wstring W(const std::string& s) { return std::wstring(s.begin(), s.end()); }
static const wchar_t* MaskName(int l) {
    static const wchar_t* n[] = { L"None", L"Aku Aku", L"Gold", L"Invulnerable" };
    return n[std::max(0, std::min(3, l))];
}
static std::wstring Clock(int s) {
    wchar_t b[32];
    swprintf(b, 32, L"%d:%02d", s / 60, s % 60);
    return b;
}
static std::wstring ClockF(const std::string& v) {
    if (v.empty() || v == "?") return L"-";
    double t = atof(v.c_str());
    if (t < 0) t = 0;
    int cs = (int)(t * 100 + 0.5);
    wchar_t b[32];
    swprintf(b, 32, L"%d:%02d.%02d", cs / 6000, (cs / 100) % 60, cs % 100);
    return b;
}
static std::function<std::wstring()> H(const wchar_t* s) { std::wstring t(s); return [t] { return t; }; }

static int StepPreset(const std::vector<int>& p, int cur, int d) {
    size_t best = 0;
    for (size_t i = 0; i < p.size(); i++) if (abs(p[i] - cur) < abs(p[best] - cur)) best = i;
    int i = std::max(0, std::min((int)p.size() - 1, (int)best + d));
    return p[i];
}
static std::wstring Mult(int pv) {
    wchar_t b[24];
    if (pv % 100 == 0) swprintf(b, 24, L"%dx", pv / 100);
    else if (pv % 10 == 0) swprintf(b, 24, L"%.1fx", pv / 100.0);
    else swprintf(b, 24, L"%.2fx", pv / 100.0);
    return b;
}

// Level table dumped from the game (SP_GameLevels), see tools/data/levels.tsv: code, name, map, crate total.
struct LevelInfo { const char* code; const wchar_t* name; const char* map; int crates; };
static const LevelInfo g_levels[] = {
    { "1-1", L"Rude Awakening", "L134", 104 },
    { "1-2", L"N.Sanity Peak", "L045", 86 },
    { "2-1", L"A Real Grind", "L077", 153 },
    { "2-2", L"Crash Compactor", "L062", 136 },
    { "2-3", L"Hit the Road", "L078", 168 },
    { "2-3B", L"Truck Stopped", "L078", 193 },
    { "2-BOSS", L"Stage Dive", "L092", 0 },
    { "3-1", L"Booty Calls", "L057", 173 },
    { "3-1B", L"Thar He Blows!", "L057", 283 },
    { "3-2", L"Hook, Line, and Sinker", "L074", 100 },
    { "3-3", L"Jetboard Jetty", "L079", 196 },
    { "4-1", L"Give It a Spin", "L113", 212 },
    { "4-1B", L"Potion Commotion", "L113", 175 },
    { "4-2", L"Draggin' On", "L071", 139 },
    { "4-3", L"Off-Balance", "L080", 187 },
    { "4-BOSS", L"Trouble Brewing", "L093", 0 },
    { "5-1", L"Off Beat", "L127", 215 },
    { "5-2", L"Home Cookin'", "L068", 398 },
    { "5-3", L"Run It Bayou", "L082", 272 },
    { "5-3B", L"No Dillo Dallying", "L082", 502 },
    { "6-1", L"Snow Way Out", "L038", 153 },
    { "6-1B", L"Ship Happens", "L038", 176 },
    { "6-2", L"Stay Frosty", "L083", 137 },
    { "6-3", L"Bears Repeating", "L084", 227 },
    { "6-3B", L"Building Bridges", "L084", 228 },
    { "6-BOSS", L"4th Time's a Charm", "L094", 0 },
    { "7-1", L"Blast to the Past", "L059", 110 },
    { "7-2", L"Fossil Fueled", "L076", 101 },
    { "7-3", L"Dino Dash", "L088", 159 },
    { "7-3B", L"Rock Blocked", "L088", 317 },
    { "8-1", L"Out for Launch", "L087", 189 },
    { "8-1B", L"Shipping Error", "L087", 230 },
    { "8-2", L"Stowing Away", "L085", 152 },
    { "8-3", L"Crash Landed", "L086", 234 },
    { "8-BOSS", L"A Hole in Space", "L095", 0 },
    { "9-1", L"Food Run", "L089", 171 },
    { "9-2", L"Rush Hour", "L090", 441 },
    { "9-3B", L"The Crate Escape", "L047", 122 },
    { "10-1", L"Nitro Processing", "L049", 135 },
    { "10-2", L"Toxic Tunnels", "L036", 273 },
    { "10-3", L"Cortex Castle", "L091", 170 },
    { "10-3B", L"Seeing Double", "L091", 130 },
    { "10-BOSS", L"The Past Unmasked", "L096", 0 },
    { "FB-1", L"Subject #218", "L172", 118 },
    { "FB-2", L"Navigational Awareness", "L104", 135 },
    { "FB-3", L"Wumpa Affinity Test", "L101", 163 },
    { "FB-4", L"Bandicoot vs Wombat Eval", "L102", 102 },
    { "FB-5", L"Outfit Durability Exam", "L105", 73 },
    { "FB-6", L"N. Brio Superior Study", "L142", 215 },
    { "FB-7", L"Diary Entry: 30th May, 1996", "L108", 175 },
    { "FB-8", L"Team Health Analysis", "L103", 148 },
    { "FB-9", L"Subject #272_final_b", "L110", 127 },
    { "FB-10", L"Countdown Crate Intro", "L145", 301 },
    { "FB-11", L"Cortex Vortex Pre-check", "L143", 190 },
    { "FB-12", L"Subject: Perameles Coco", "L139", 124 },
    { "FB-13", L"N. Gin N.Terview", "L144", 192 },
    { "FB-14", L"Nitro Bounce Crate Test", "L147", 164 },
    { "FB-15", L"N. Gin's N.Genious N.Bouncers", "L146", 171 },
    { "FB-16", L"Mammal Manipulation", "L109", 210 },
    { "FB-17", L"Replacement Considerations", "L106", 331 },
    { "FB-18", L"Overall Fitness Exam", "L149", 99 },
    { "FB-19", L"Tech Check", "L150", 142 },
    { "FB-20", L"Resilience Evaluation", "L148", 130 },
    { "FB-21", L"The Gauntlet", "L107", 118 },
};

// The level being played. A B level shares its map with the main level (2-3 / 2-3B), so the row comes from the
// crate total (every shared pair has a different one), else from the game's front end (level_row) when it fits the
// map. Returns nullptr when unknown; if it can't tell the pair apart it returns the main level and sets *other.
static const LevelInfo* CurrentLevel(const LevelInfo** other = nullptr) {
    if (other) *other = nullptr;
    std::string row = St("level_row"), map = St("level");
    std::string m = map.substr(0, map.find('_'));
    int crates = St("crates_total").empty() ? -1 : atoi(St("crates_total").c_str());
    std::vector<const LevelInfo*> onMap;
    for (auto& l : g_levels) if (_stricmp(m.c_str(), l.map) == 0) onMap.push_back(&l);
    if (onMap.empty()) return nullptr;
    const LevelInfo* pick = nullptr;
    for (auto* l : onMap) if (l->crates == crates) pick = l;     // the loaded level's own total: most reliable
    if (!pick) for (auto* l : onMap) if (row == l->code) pick = l;
    if (!pick && onMap.size() == 1) pick = onMap[0];
    if (pick) return pick;
    if (other) *other = onMap[1];
    return onMap[0];
}

// "4-2  Draggin' On" for the level in the stats strip.
static std::wstring LevelLabel() {
    const LevelInfo* other = nullptr;
    const LevelInfo* l = CurrentLevel(&other);
    if (!l) return St("level").empty() ? std::wstring(L"-") : W(St("level"));
    std::wstring s = W(l->code) + L"  " + l->name;
    if (other) s += L" (or " + W(other->code) + L")";
    return s;
}
static const wchar_t* LevelName(const std::string& code) {
    for (auto& l : g_levels) if (code == l.code) return l.name;
    return L"";
}

// ---------------------------------------------------------------------------------------------
// Hidden gems page data. tools/build_gems.py turns FluffyCobra's two Steam guides (saved by the user) into
// normal.txt / nverted.txt + pictures. Looked for in "C4Trainer_gems" next to the exe (Ally: ~/Desktop/Cheats),
// or trainer\gems when run from trainer\bin. The author and commenters are credited on the page.
// ---------------------------------------------------------------------------------------------
struct GemEntry {
    std::string code;
    std::wstring name, world, text;
    std::vector<std::wstring> imgs;                                  // full paths
    std::vector<std::pair<std::wstring, std::wstring>> tips;         // (commenter, tip)
};
struct GemGuide { std::wstring title, author, url; std::vector<GemEntry> entries; };
static GemGuide g_guides[2];                 // 0 = normal, 1 = N.Verted
static std::wstring g_gemsDir;
static std::vector<std::string> g_gemCodes;  // levels with an entry in either guide, in game order
struct GemRow { int gem; std::wstring dim, world; };   // gem = index in g_gemCodes, -1 = dimension heading
static std::vector<GemRow> g_gemRows;
static int g_page = 0;                       // 0 = cheats, 1 = hidden gems
static int g_gemSel = 0, g_gemMode = 0, g_gemPic = 0;
static float g_gemScrollPx = 0.f;             // level list scroll, in canvas pixels
static std::string g_gemAuto;                // the in-game level + mode the page last followed

static std::wstring Unesc(const std::string& s) {
    std::wstring o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i + 1 < s.size()) { char n = s[++i]; o += (n == 'n') ? L'\n' : (wchar_t)(unsigned char)n; }
        else o += (wchar_t)(unsigned char)s[i];
    }
    return o;
}

static void LoadGems() {
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    std::wstring dir(exe);
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
    for (const std::wstring& c : { dir + L"C4Trainer_gems\\", dir + L"..\\gems\\" })
        if (GetFileAttributesW((c + L"normal.txt").c_str()) != INVALID_FILE_ATTRIBUTES) { g_gemsDir = c; break; }
    if (g_gemsDir.empty()) return;
    const wchar_t* files[2] = { L"normal.txt", L"nverted.txt" };
    for (int m = 0; m < 2; m++) {
        std::string t;
        if (!ReadAll(g_gemsDir + files[m], t)) continue;
        GemGuide& gd = g_guides[m];
        size_t p = 0;
        while (p < t.size()) {
            size_t e = t.find('\n', p);
            if (e == std::string::npos) e = t.size();
            std::string line = t.substr(p, e - p);
            p = e + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            std::vector<std::string> f;
            for (size_t a = 0;;) {
                size_t b = line.find('\t', a);
                f.push_back(line.substr(a, b == std::string::npos ? std::string::npos : b - a));
                if (b == std::string::npos) break;
                a = b + 1;
            }
            if (f[0] == "guide" && f.size() > 1) gd.title = Unesc(f[1]);
            else if (f[0] == "author" && f.size() > 1) gd.author = Unesc(f[1]);
            else if (f[0] == "url" && f.size() > 1) gd.url = Unesc(f[1]);
            else if (f[0] == "level" && f.size() >= 4) {
                GemEntry ge; ge.code = f[1]; ge.name = Unesc(f[2]); ge.world = Unesc(f[3]);
                gd.entries.push_back(ge);
            } else if (!gd.entries.empty()) {
                GemEntry& ge = gd.entries.back();
                if (f[0] == "img" && f.size() > 1) {
                    std::wstring r = Unesc(f[1]);
                    std::replace(r.begin(), r.end(), L'/', L'\\');
                    ge.imgs.push_back(g_gemsDir + r);
                } else if (f[0] == "text" && f.size() > 1) ge.text = Unesc(f[1]);
                else if (f[0] == "tip" && f.size() > 2) ge.tips.push_back({ Unesc(f[1]), Unesc(f[2]) });
            }
        }
    }
    for (auto& l : g_levels)
        for (int m = 0; m < 2; m++) {
            bool has = false;
            for (auto& e : g_guides[m].entries) if (e.code == l.code) has = true;
            if (has) { g_gemCodes.push_back(l.code); break; }
        }
    std::string lastDim;
    for (int i = 0; i < (int)g_gemCodes.size(); i++) {
        const std::string& c = g_gemCodes[i];
        std::string dim = c.substr(0, c.find('-'));
        if (dim != lastDim) {
            lastDim = dim;
            std::wstring world;
            for (int m = 0; m < 2 && world.empty(); m++)
                for (auto& e : g_guides[m].entries) if (e.code == c) world = e.world;
            g_gemRows.push_back({ -1, W(dim), world });
        }
        g_gemRows.push_back({ i, L"", L"" });
    }
}

static const GemEntry* FindGem(int mode, const std::string& code) {
    for (auto& e : g_guides[mode].entries) if (e.code == code) return &e;
    return nullptr;
}
static const GemEntry* CurGem() {
    if (g_gemCodes.empty()) return nullptr;
    return FindGem(g_gemMode, g_gemCodes[g_gemSel]);
}

// The page follows the level being played (and its mode), but only when that changes, so browsing isn't undone.
static void GemFollowGame() {
    if (!InLevel()) return;
    const LevelInfo* other = nullptr;
    const LevelInfo* cur = CurrentLevel(&other);
    if (!cur || other) return;
    std::string nv = St("nverted");
    std::string key = std::string(cur->code) + "|" + nv;
    if (key == g_gemAuto) return;
    g_gemAuto = key;
    for (int i = 0; i < (int)g_gemCodes.size(); i++)
        if (g_gemCodes[i] == cur->code) { g_gemSel = i; g_gemPic = 0; }
    if (nv == "1") g_gemMode = 1; else if (nv == "0") g_gemMode = 0;
}

static void GemMove(int d) {
    int n = (int)g_gemCodes.size();
    if (!n) return;
    int s = std::max(0, std::min(n - 1, g_gemSel + d));
    if (s != g_gemSel) { g_gemSel = s; g_gemPic = 0; }
}
static void GemPic(int d) {
    const GemEntry* e = CurGem();
    if (!e || e->imgs.size() < 2) return;
    int n = (int)e->imgs.size();
    g_gemPic = (g_gemPic + d + n) % n;
}
static void GemToggleMode() { g_gemMode ^= 1; g_gemPic = 0; }

static ULONGLONG g_finishArmedAt = 0;   // Finish level needs a second press within 3 s

static void BuildRows() {
    g_secs.clear();
    static const std::vector<int> speeds = { 10, 25, 50, 75, 100, 125, 150, 200, 300 };
    static const std::vector<int> jumps = { 100, 150, 200, 300, 400 };
    static const std::vector<int> runs = { 100, 125, 150, 200, 250, 300 };

    // ---- Column 1: Crash himself ----
    Section cr{ L"CRASH", IC_CRASH, 0 };
    cr.rows.push_back({ K_TOGGLE, L"Invincibility", H(L"Enemies and hazards can't hurt Crash."),
        "invincible", [] { return g_set.invincible; }, nullptr, nullptr, [] { Flip(g_set.invincible, L"Invincibility"); } });
    cr.rows.push_back({ K_TOGGLE, L"Infinite double jump", H(L"Double jump again and again, mid-air. Cortex: jump and air-dash again and again."),
        "inf_double_jump", [] { return g_set.inf_double_jump; }, nullptr, nullptr, [] { Flip(g_set.inf_double_jump, L"Infinite double jump"); } });
    cr.rows.push_back({ K_VALUE, L"Moon jump", H(L"Jump higher (multiplies jump height). Works on the double jump too."),
        "jump_boost", nullptr, [] { return g_set.jump_boost == 100 ? std::wstring(L"Off") : Mult(g_set.jump_boost); },
        [](int d) { g_set.jump_boost = StepPreset(jumps, g_set.jump_boost, d); SaveSettings(); }, nullptr });
    cr.rows.push_back({ K_VALUE, L"Run speed", H(L"Crash runs faster, on the ground and in the air."),
        "run_speed", nullptr, [] { return g_set.run_speed == 100 ? std::wstring(L"Off") : Mult(g_set.run_speed); },
        [](int d) { g_set.run_speed = StepPreset(runs, g_set.run_speed, d); SaveSettings(); }, nullptr });
    g_secs.push_back(cr);

    Section mk{ L"AKU AKU MASK", IC_MASK, 0 };
    mk.rows.push_back({ K_VALUE, L"Mask level", H(L"Press A, pick a mask with left/right, then press X to get it."),
        "mask", nullptr, [] { return std::wstring(MaskName(g_maskLevel)); },
        [](int d) { g_maskLevel = std::max(0, std::min(3, g_maskLevel + d)); },
        [] {
            if (!InLevel()) { Toast(L"Enter a level first"); return; }
            SendCommand("mask " + std::to_string(g_maskLevel)); Toast(std::wstring(L"Mask: ") + MaskName(g_maskLevel));
        } });
    mk.rows.push_back({ K_TOGGLE, L"Keep mask",
        [] { return g_set.mask_lock >= 0 ? std::wstring(L"Keeping at least ") + MaskName(g_set.mask_lock) + L": the mask comes back after every hit."
                                         : std::wstring(L"Keeps at least the mask level picked above: it comes back after every hit."); },
        "mask", [] { return g_set.mask_lock >= 0; }, nullptr, nullptr,
        [] {
            if (g_set.mask_lock >= 0) { g_set.mask_lock = -1; SaveSettings(); Toast(L"Keep mask: off"); return; }
            if (g_maskLevel < 1) { Toast(L"Pick Aku Aku, Gold or Invulnerable in Mask level first"); return; }
            g_set.mask_lock = g_maskLevel; SaveSettings();
            Toast(std::wstring(L"Keep mask: ") + MaskName(g_maskLevel));
        } });
    g_secs.push_back(mk);

    // ---- Column 2: the level ----
    Section cb{ L"CRATES", IC_CRATE, 2 };
    cb.rows.push_back({ K_BUTTON, L"Break all crates",
        [] {
            std::string lb = St("last_break");
            std::wstring base = L"Breaks every loaded crate except checkpoints. Press again in new areas.";
            return lb.empty() ? base : base + L"  Last time: " + W(lb) + L".";
        },
        "break_crates", nullptr, [] { return std::wstring(L"Break"); }, nullptr,
        [] {
            if (!InLevel()) { Toast(L"Enter a level first"); return; }
            SendCommand("break_crates"); Toast(L"Breaking every loaded crate");
        } });
    cb.rows.push_back({ K_TOGGLE, L"Crate locator", H(L"Hold L2 (or Tab) to see every crate through walls."),
        "crate_locator", [] { return g_set.crate_locator; }, nullptr, nullptr, [] { Flip(g_set.crate_locator, L"Crate locator"); } });
    g_secs.push_back(cb);

    Section lv{ L"LEVEL", IC_FLAG, 1 };
    lv.rows.push_back({ K_TOGGLE, L"Freeze death counter", H(L"Deaths stop counting up."),
        "deaths_freeze", [] { return g_set.deaths_freeze; }, nullptr, nullptr, [] { Flip(g_set.deaths_freeze, L"Freeze death counter"); } });
    lv.rows.push_back({ K_VALUE, L"Set death count", H(L"Press A, pick a number with left/right, then press X to set it."),
        "deaths_set", nullptr, [] { return Num(g_deathsTarget); },
        [](int d) { g_deathsTarget = std::max(0, std::min(999, g_deathsTarget + d)); },
        [] { SendCommand("deaths " + std::to_string(g_deathsTarget)); Toast(L"Death count set to " + Num(g_deathsTarget)); } });
    lv.rows.push_back({ K_VALUE, L"Game speed", H(L"Slows the whole game down or speeds it up. The time-trial clock follows it."),
        "game_speed", nullptr, [] { return g_set.game_speed == 100 ? std::wstring(L"Normal") : Mult(g_set.game_speed); },
        [](int d) { g_set.game_speed = StepPreset(speeds, g_set.game_speed, d); SaveSettings(); }, nullptr });
    lv.rows.push_back({ K_BUTTON, L"Finish level",
        [] {
            std::string lf = St("last_finish");
            std::wstring base = L"Ends the level the normal way (results screen, saved like any finish). Press A twice.";
            return lf.empty() ? base : base + L"  Last time: " + W(lf) + L".";
        },
        "finish_level", nullptr,
        [] { return GetTickCount64() - g_finishArmedAt < 3000 ? std::wstring(L"Press again") : std::wstring(L"Finish"); }, nullptr,
        [] {
            if (!InLevel()) { Toast(L"Enter a level first"); return; }
            ULONGLONG now = GetTickCount64();
            if (now - g_finishArmedAt >= 3000) { g_finishArmedAt = now; Toast(L"Press A again to finish the level"); return; }
            g_finishArmedAt = 0;
            SendCommand("finish_level"); Toast(L"Finishing: switch back to the game to see the ending");
        } });
    g_secs.push_back(lv);

    // ---- Column 3: time trial + trainer ----
    Section tt{ L"TIME TRIAL", IC_CLOCK, 2 };
    tt.rows.push_back({ K_TOGGLE, L"Freeze clock", H(L"Stops the time-trial clock. Time crates give nothing while it is frozen."),
        "tt_freeze", [] { return g_set.tt_freeze; }, nullptr, nullptr, [] { Flip(g_set.tt_freeze, L"Freeze clock"); } });
    tt.rows.push_back({ K_VALUE, L"Set clock", H(L"Press A, pick a time with left/right, then press X to set the running clock to it."),
        "tt_set", nullptr, [] { return Clock(g_ttSeconds); },
        [](int d) { g_ttSeconds = std::max(0, std::min(5999, g_ttSeconds + d)); },
        [] {
            if (St("tt_active") != "1") { Toast(L"Start a time trial first"); return; }
            SendCommand("ttclock " + std::to_string(g_ttSeconds)); Toast(L"Clock set to " + Clock(g_ttSeconds));
        } });
    auto crate = [&](const wchar_t* label, int* v) {
        tt.rows.push_back({ K_VALUE, label, H(L"Seconds this time crate takes off the clock (game default is its number)."),
            "crate_bonus", nullptr, [v] { return Num(*v) + L" s"; },
            [v](int d) { *v = std::max(0, std::min(60, *v + d)); SaveSettings(); }, nullptr });
    };
    crate(L"1-second crate gives", &g_set.crate1_bonus);
    crate(L"2-second crate gives", &g_set.crate2_bonus);
    crate(L"3-second crate gives", &g_set.crate3_bonus);
    g_secs.push_back(tt);

    Section tr{ L"TRAINER", IC_SLIDERS, 1 };
    tr.rows.push_back({ K_TOGGLE, L"Pause game in trainer", H(L"The game pauses while this window is in front, so it ignores your controller."),
        nullptr, [] { return g_set.pause_in_trainer; }, nullptr, nullptr, [] { Flip(g_set.pause_in_trainer, L"Pause game in trainer"); } });
    tr.rows.push_back({ K_VALUE, L"Handheld mode",
        H(L"Draws the trainer full screen at this resolution, so it stays sharp. Pick your screen's (Ally X: 1920 x 1080). Off = normal window."),
        nullptr, nullptr,
        [] { return g_handheld ? Num(kHandheld[g_handheld].w) + L" x " + Num(kHandheld[g_handheld].h) : std::wstring(L"Off"); },
        [](int d) {
            int n = std::max(0, std::min(kHandheldN - 1, g_handheld + d));
            if (n == g_handheld) return;
            g_handheld = n; SaveTrainerIni(); ApplyWindowMode();
        }, nullptr });
    tr.rows.push_back({ K_BUTTON, L"All cheats off", H(L"Switches every cheat off and puts speeds back to normal."),
        nullptr, nullptr, [] { return std::wstring(L"Reset"); }, nullptr,
        [] {
            bool pause = g_set.pause_in_trainer, focus = g_set.trainer_focus;
            g_set = Settings();
            g_set.pause_in_trainer = pause; g_set.trainer_focus = focus;
            SaveSettings(); Toast(L"All cheats are off");
        } });
    g_secs.push_back(tr);

    g_flat.clear();
    for (int col = 0; col < 3; col++)
        for (int s = 0; s < (int)g_secs.size(); s++)
            if (g_secs[s].column == col)
                for (int r = 0; r < (int)g_secs[s].rows.size(); r++) g_flat.push_back({ s, r });
}

static const wchar_t* DisabledReason(const Row& r) {
    if (r.cap && !Cap(r.cap)) return L"Coming soon";
    if (r.cap && strcmp(r.cap, "crate_bonus") == 0 && g_set.tt_freeze) return L"Clock frozen";
    return nullptr;
}

// ---------------------------------------------------------------------------------------------
// Drawing: flat dark theme on a 1280x720 canvas, scaled + letterboxed to the window.
// ---------------------------------------------------------------------------------------------
static HWND g_hwnd;
static const float DW = 1280.f, DH = 720.f;
static float g_scale = 1.f, g_ox = 0.f, g_oy = 0.f;
static FontFamily* g_fam = nullptr;
static std::map<int, Font*> g_fontCache;

static std::vector<RectF> g_hitRow, g_hitMinus, g_hitPlus, g_hitApply;   // indexed like g_flat

static const Color C_BG(255, 15, 17, 21);
static const Color C_PANEL(255, 24, 27, 34);
static const Color C_BORDER(255, 44, 49, 61);
static const Color C_ACTIVEBORDER(255, 70, 62, 52);
static const Color C_SELBG(255, 42, 47, 61);
static const Color C_SELEDGE(255, 120, 84, 44);
static const Color C_FIELD(255, 33, 37, 47);
static const Color C_EDITBG(255, 58, 44, 30);
static const Color C_XBLUE(255, 92, 156, 240);
static const Color C_AGREEN(255, 108, 200, 110);
static const Color C_TEXT(255, 240, 242, 246);
static const Color C_MUTED(255, 172, 179, 197);
static const Color C_FAINT(255, 122, 130, 150);
static const Color C_ACCENT(255, 242, 140, 28);
static const Color C_OFF(255, 64, 70, 87);
static const Color C_GOOD(255, 92, 200, 120);
static const Color C_BAD(255, 232, 90, 80);

static Font* F(float px, bool bold = false) {
    int key = (int)(px * 10) + (bold ? 100000 : 0);
    auto it = g_fontCache.find(key);
    if (it != g_fontCache.end()) return it->second;
    Font* f = new Font(g_fam, px, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    g_fontCache[key] = f;
    return f;
}

static void LoadFonts() {
    for (const wchar_t* name : { L"Segoe UI", L"Arial", L"Tahoma" }) {
        FontFamily* f = new FontFamily(name);
        if (f->IsAvailable()) { g_fam = f; return; }
        delete f;
    }
    g_fam = FontFamily::GenericSansSerif()->Clone();
}

static void RoundPath(GraphicsPath& p, RectF r, float rad) {
    rad = std::min(rad, std::min(r.Width, r.Height) / 2.f);
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}
static void FillRound(Graphics& g, RectF r, float rad, Color c) {
    GraphicsPath p; RoundPath(p, r, rad); SolidBrush b(c); g.FillPath(&b, &p);
}
static void StrokeRound(Graphics& g, RectF r, float rad, Color c, float w = 1.f) {
    GraphicsPath p; RoundPath(p, r, rad); Pen pen(c, w); g.DrawPath(&pen, &p);
}

enum { AL_LEFT, AL_CENTER, AL_RIGHT };
static void Text(Graphics& g, const std::wstring& s, Font* f, RectF r, Color c, int align = AL_LEFT) {
    StringFormat sf;
    sf.SetAlignment(align == AL_LEFT ? StringAlignmentNear : align == AL_CENTER ? StringAlignmentCenter : StringAlignmentFar);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush b(c);
    g.DrawString(s.c_str(), (INT)s.size(), f, r, &sf, &b);
}

// Thin line icons (section headings), drawn in a 20x20 box.
static void LineIcon(Graphics& g, int id, float x, float y, Color c) {
    Pen p(c, 1.8f);
    p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound);
    SolidBrush b(c);
    switch (id) {
    case IC_CLOCK:
        g.DrawEllipse(&p, x + 2, y + 2, 16.f, 16.f);
        g.DrawLine(&p, x + 10, y + 10, x + 10, y + 5.5f);
        g.DrawLine(&p, x + 10, y + 10, x + 13.5f, y + 12);
        break;
    case IC_SKULL: {
        g.DrawEllipse(&p, x + 3, y + 2, 14.f, 12.f);
        g.DrawLine(&p, x + 7, y + 14, x + 7, y + 18); g.DrawLine(&p, x + 10, y + 14, x + 10, y + 18); g.DrawLine(&p, x + 13, y + 14, x + 13, y + 18);
        g.DrawLine(&p, x + 7, y + 18, x + 13, y + 18);
        g.FillEllipse(&b, x + 6, y + 6.5f, 3.f, 3.f); g.FillEllipse(&b, x + 11, y + 6.5f, 3.f, 3.f);
        break;
    }
    case IC_CRASH: {
        PointF a[] = { { x + 4, y + 10 }, { x + 10, y + 4 }, { x + 16, y + 10 } };
        PointF bb[] = { { x + 4, y + 16 }, { x + 10, y + 10 }, { x + 16, y + 16 } };
        g.DrawLines(&p, a, 3); g.DrawLines(&p, bb, 3);
        break;
    }
    case IC_SPEED: {
        PointF bolt[] = { { x + 12, y + 2 }, { x + 4, y + 11 }, { x + 10, y + 11 }, { x + 8, y + 18 }, { x + 16, y + 8 }, { x + 10, y + 8 } };
        g.DrawPolygon(&p, bolt, 6);
        break;
    }
    case IC_CRATE:
        g.DrawRectangle(&p, x + 3, y + 3, 14.f, 14.f);
        g.DrawLine(&p, x + 3, y + 17, x + 17, y + 3);
        break;
    case IC_SLIDERS:
        for (int i = 0; i < 3; i++) {
            float yy = y + 4 + i * 6.f;
            g.DrawLine(&p, x + 2, yy, x + 18, yy);
            float kx = x + (i == 0 ? 12 : i == 1 ? 6 : 14);
            SolidBrush bg(C_PANEL); g.FillEllipse(&bg, kx - 2.5f, yy - 2.5f, 5.f, 5.f);
            g.DrawEllipse(&p, kx - 2.5f, yy - 2.5f, 5.f, 5.f);
        }
        break;
    case IC_MASK:   // tiki mask: tall oval, two eyes, a mouth
        g.DrawEllipse(&p, x + 4, y + 2, 12.f, 16.f);
        g.DrawLine(&p, x + 7, y + 8, x + 9, y + 8); g.DrawLine(&p, x + 11, y + 8, x + 13, y + 8);
        g.DrawLine(&p, x + 7.5f, y + 13.5f, x + 12.5f, y + 13.5f);
        break;
    case IC_FLAG: {
        g.DrawLine(&p, x + 5, y + 2, x + 5, y + 18);
        PointF f[] = { { x + 5, y + 3 }, { x + 16, y + 3 }, { x + 13, y + 7.5f }, { x + 16, y + 12 }, { x + 5, y + 12 } };
        g.DrawLines(&p, f, 5);
        break;
    }
    }
}

static float TextW(Graphics& g, const std::wstring& s, Font* f) {
    StringFormat sf; RectF bb;
    g.MeasureString(s.c_str(), (INT)s.size(), f, PointF(0, 0), &sf, &bb);
    return bb.Width;
}

// Small round button badge ("A" on a selected button, "X" on a selected Set), so it's clear which button presses it.
static void Badge(Graphics& g, const wchar_t* letter, float x, float cy, Color fill, Color txt) {
    SolidBrush b(fill); g.FillEllipse(&b, x, cy - 9, 18.f, 18.f);
    Text(g, letter, F(12, true), RectF(x, cy - 9, 18, 18), txt, AL_CENTER);
}

static void DrawTabs(Graphics& g, float x);

static void DrawHeader(Graphics& g) {
    // Title + connection
    Text(g, L"C4 Trainer", F(26, true), RectF(28, 10, 240, 42), C_TEXT);
    float tw = TextW(g, L"C4 Trainer", F(26, true));
    DrawTabs(g, 28 + tw + 24);

    std::wstring status; Color dot;
    if (g_gamePid == 0) { status = L"Game not running"; dot = C_BAD; }
    else if (g_modDir.empty()) { status = L"C4Access mod not installed"; dot = C_BAD; }
    else if (!ModAlive()) { status = L"Waiting for the mod..."; dot = C_ACCENT; }
    else if (InLevel()) { status = L"Connected, in a level"; dot = C_GOOD; }
    else { status = L"Connected, in menus"; dot = C_GOOD; }
    {
        float sw = TextW(g, status, F(15));
        RectF pill(1256 - sw - 44, 14, sw + 44, 32);
        FillRound(g, pill, 16, C_PANEL);
        StrokeRound(g, pill, 16, C_BORDER);
        SolidBrush db(dot); g.FillEllipse(&db, pill.X + 14, pill.Y + 11, 10.f, 10.f);
        Text(g, status, F(15), RectF(pill.X + 30, pill.Y, sw + 10, pill.Height), C_TEXT);
    }

    if (g_page != 0) return;   // the gems page uses this space

    // Live stats strip
    RectF strip(24, 58, 1232, 60);
    FillRound(g, strip, 10, C_PANEL);
    StrokeRound(g, strip, 10, C_BORDER);
    bool lv = InLevel();
    std::wstring mask = L"-";
    if (lv && !St("mask").empty() && St("mask") != "?") mask = MaskName(atoi(St("mask").c_str()));
    struct Stat { const wchar_t* label; std::wstring value; bool hot; };
    Stat stats[] = {
        { lv && St("nverted") == "1" ? L"LEVEL - N.VERTED" : L"LEVEL", lv ? LevelLabel() : L"-", lv && St("nverted") == "1" },
        { L"DEATHS", lv ? W(St("deaths")) : L"-", false },
        { L"AKU AKU", mask, false },
        { L"CRATES", lv && !St("crates_total").empty() ? W(St("crates_broken")) + L" / " + W(St("crates_total")) : L"-", false },
        { L"WUMPA", lv && !St("wumpa").empty() ? W(St("wumpa")) : L"-", false },
        { g_set.tt_freeze ? L"TT CLOCK (FROZEN)" : L"TT CLOCK", lv && St("tt_active") == "1" ? ClockF(St("tt_save")) : L"-", g_set.tt_freeze },
    };
    const float LVW = 300.f, cwo = (strip.Width - LVW) / 5.f;   // the level name gets a wider cell
    Pen div(C_BORDER, 1.f);
    for (int i = 0; i < 6; i++) {
        float x = strip.X + (i == 0 ? 0.f : LVW + (i - 1) * cwo), cw = (i == 0 ? LVW : cwo);
        if (i > 0) g.DrawLine(&div, x, strip.Y + 12, x, strip.Y + strip.Height - 12);
        Text(g, stats[i].label, F(12, true), RectF(x + 18, strip.Y + 7, cw - 26, 18), stats[i].hot ? C_ACCENT : C_FAINT);
        Text(g, stats[i].value, F(19, true), RectF(x + 18, strip.Y + 25, cw - 26, 28), C_TEXT);
    }
}

static void DrawSections(Graphics& g) {
    const float GAP = 16.f, COLW = (1232.f - 2 * GAP) / 3.f;
    const float COLX[3] = { 24.f, 24.f + COLW + GAP, 24.f + 2 * (COLW + GAP) };
    const float TOP = 134.f, HEAD = 46.f, ROWH = 54.f, PADB = 6.f;
    float colY[3] = { TOP, TOP, TOP };
    g_hitRow.assign(g_flat.size(), RectF()); g_hitMinus.assign(g_flat.size(), RectF());
    g_hitPlus.assign(g_flat.size(), RectF()); g_hitApply.assign(g_flat.size(), RectF());
    Ref cur = g_flat.empty() ? Ref{ -1, -1 } : g_flat[g_sel];
    const Color DARK(255, 20, 20, 24);

    for (int s = 0; s < (int)g_secs.size(); s++) {
        Section& sec = g_secs[s];
        float x = COLX[sec.column], y = colY[sec.column];
        float h = HEAD + sec.rows.size() * ROWH + PADB;
        RectF pr(x, y, COLW, h);
        bool active = (cur.s == s);
        FillRound(g, pr, 10, C_PANEL);
        StrokeRound(g, pr, 10, active ? C_ACTIVEBORDER : C_BORDER);
        if (active) FillRound(g, RectF(x + 14, y, COLW - 28, 3), 1.5f, C_ACCENT);   // this is the section LB/RB is on
        LineIcon(g, sec.icon, x + 16, y + 13, active ? C_ACCENT : C_MUTED);
        Text(g, sec.name, F(14, true), RectF(x + 46, y + 4, COLW - 60, HEAD - 6), active ? C_TEXT : C_MUTED);
        Pen line(C_BORDER, 1.f); g.DrawLine(&line, x + 1, y + HEAD - 1, x + COLW - 1, y + HEAD - 1);

        for (int r = 0; r < (int)sec.rows.size(); r++) {
            const Row& row = sec.rows[r];
            int fi = 0;
            for (int k = 0; k < (int)g_flat.size(); k++) if (g_flat[k].s == s && g_flat[k].r == r) { fi = k; break; }
            bool sel = (cur.s == s && cur.r == r);
            const wchar_t* why = DisabledReason(row);
            bool en = (why == nullptr);
            RectF rr(x + 6, y + HEAD + r * ROWH + 3, COLW - 12, ROWH - 6);
            g_hitRow[fi] = rr;
            if (sel) {
                FillRound(g, rr, 8, C_SELBG);
                StrokeRound(g, rr, 8, C_SELEDGE, 1.2f);
                FillRound(g, RectF(rr.X + 1, rr.Y + 10, 4, rr.Height - 20), 2.f, C_ACCENT);
            }

            float right = rr.X + rr.Width - 12, cy = rr.Y + rr.Height / 2;
            float ctrlLeft = right;   // left edge of the control on the right; the label stops before it
            if (!en) {
                float ww = TextW(g, why, F(14));
                ctrlLeft = right - ww;
                Text(g, why, F(14), RectF(right - ww - 4, rr.Y, ww + 4, rr.Height), C_FAINT, AL_RIGHT);
            } else if (row.kind == K_TOGGLE) {
                bool on = row.isOn && row.isOn();
                RectF sw(right - 48, cy - 13, 48, 26);
                FillRound(g, sw, 13, on ? C_ACCENT : C_OFF);
                SolidBrush knob(on ? Color(255, 255, 255, 255) : Color(255, 205, 210, 222));
                g.FillEllipse(&knob, on ? sw.X + sw.Width - 23 : sw.X + 3, sw.Y + 3, 20.f, 20.f);
                ctrlLeft = sw.X;
            } else if (row.kind == K_VALUE) {
                bool ed = sel && g_editing;
                float vw = row.activate ? 128.f : 150.f, vx = right - vw;
                if (row.activate) {
                    RectF ar(right - 66, cy - 15, 66, 30);
                    g_hitApply[fi] = ar;
                    if (sel) {
                        FillRound(g, ar, 7, C_ACCENT);
                        Badge(g, L"X", ar.X + 8, cy, DARK, C_ACCENT);
                        Text(g, L"Set", F(14, true), RectF(ar.X + 28, ar.Y, ar.Width - 32, ar.Height), DARK, AL_CENTER);
                    } else {
                        StrokeRound(g, ar, 7, C_ACCENT, 1.4f);
                        Text(g, L"Set", F(14, true), ar, C_ACCENT, AL_CENTER);
                    }
                    vx = right - 66 - 8 - vw;
                }
                RectF vb(vx, cy - 15, vw, 30);
                g_hitMinus[fi] = RectF(vb.X - 4, rr.Y, 44, rr.Height);
                g_hitPlus[fi] = RectF(vb.X + vw - 40, rr.Y, 44, rr.Height);
                FillRound(g, vb, 7, ed ? C_EDITBG : C_FIELD);
                if (ed) StrokeRound(g, vb, 7, C_ACCENT, 2.f);          // editing: left/right change this value
                else if (sel) StrokeRound(g, vb, 7, C_SELEDGE, 1.2f);
                SolidBrush ab(ed ? C_ACCENT : sel ? C_MUTED : C_FAINT);
                PointF l[] = { { vb.X + 15, cy - 6 }, { vb.X + 8, cy }, { vb.X + 15, cy + 6 } };
                PointF rt[] = { { vb.X + vw - 15, cy - 6 }, { vb.X + vw - 8, cy }, { vb.X + vw - 15, cy + 6 } };
                g.FillPolygon(&ab, l, 3); g.FillPolygon(&ab, rt, 3);
                Text(g, row.value ? row.value() : L"", F(16, true), RectF(vb.X + 20, vb.Y, vw - 40, vb.Height), C_TEXT, AL_CENTER);
                ctrlLeft = vb.X;
            } else if (row.kind == K_BUTTON) {
                RectF br(right - 124, cy - 15, 124, 30);
                std::wstring bt = row.value ? row.value() : L"";
                if (sel) {
                    FillRound(g, br, 7, C_ACCENT);
                    if (g_padMode) {
                        Badge(g, L"A", br.X + 9, cy, DARK, C_ACCENT);
                        Text(g, bt, F(14, true), RectF(br.X + 28, br.Y, br.Width - 34, br.Height), DARK, AL_CENTER);
                    } else Text(g, bt, F(14, true), br, DARK, AL_CENTER);
                } else {
                    StrokeRound(g, br, 7, C_ACCENT, 1.4f);
                    Text(g, bt, F(14, true), br, C_ACCENT, AL_CENTER);
                }
                ctrlLeft = br.X;
            } else {
                std::wstring v = row.value ? row.value() : L"";
                float ww = TextW(g, v, F(17, true));
                Text(g, v, F(17, true), RectF(right - ww - 4, rr.Y, ww + 4, rr.Height), C_ACCENT, AL_RIGHT);
                ctrlLeft = right - ww;
            }
            Text(g, row.label, F(17), RectF(rr.X + 16, rr.Y, std::max(40.f, ctrlLeft - rr.X - 24), rr.Height), en ? C_TEXT : C_FAINT);
        }
        colY[sec.column] += h + GAP;
    }
}

// Gem pictures, decoded on first use; the last few are kept.
static std::vector<std::pair<std::wstring, Bitmap*>> g_imgCache;
static Bitmap* GemImage(const std::wstring& path) {
    for (auto& c : g_imgCache) if (c.first == path) return c.second;
    Bitmap* b = Bitmap::FromFile(path.c_str());
    if (b && b->GetLastStatus() != Ok) { delete b; b = nullptr; }
    g_imgCache.push_back({ path, b });
    if (g_imgCache.size() > 6) { delete g_imgCache.front().second; g_imgCache.erase(g_imgCache.begin()); }
    return b;
}

// Word-wrapped text from the top-left of r (cut with "..." if it doesn't fit). Returns the height used.
static float TextWrap(Graphics& g, const std::wstring& s, Font* f, RectF r, Color c) {
    StringFormat sf;
    sf.SetAlignment(StringAlignmentNear);
    sf.SetLineAlignment(StringAlignmentNear);
    sf.SetTrimming(StringTrimmingEllipsisWord);
    SolidBrush b(c);
    g.DrawString(s.c_str(), (INT)s.size(), f, r, &sf, &b);
    RectF bb;
    g.MeasureString(s.c_str(), (INT)s.size(), f, r, &sf, &bb);
    return std::min(bb.Height, r.Height);
}

static RectF g_hitTab[2], g_hitGemMode[2], g_hitPicPrev, g_hitPicNext;
// The Hidden gems page needs the guide data (built from FluffyCobra's Steam guides, not distributed).
// Without it the trainer is just the Cheats page: no second tab, no LB/RB hint.
static bool HasGems() { return !g_gemsDir.empty(); }
static std::vector<RectF> g_hitGemRow;   // indexed like g_gemCodes (rows scrolled out of view stay empty)

// Page tabs next to the title, with the buttons that switch them.
static void DrawTabs(Graphics& g, float x) {
    const wchar_t* names[2] = { L"Cheats", L"Hidden gems" };
    const Color DARK(255, 20, 20, 24);
    for (int i = 0; i < (HasGems() ? 2 : 1); i++) {
        float w = TextW(g, names[i], F(15, true)) + 32;
        RectF r(x, 14, w, 32);
        g_hitTab[i] = r;
        if (i == g_page) FillRound(g, r, 16, C_ACCENT);
        else { FillRound(g, r, 16, C_PANEL); StrokeRound(g, r, 16, C_BORDER); }
        Text(g, names[i], F(15, true), r, i == g_page ? DARK : C_MUTED, AL_CENTER);
        x += w + 8;
    }
}

// Height of word-wrapped text at width w.
static float MeasureWrap(Graphics& g, const std::wstring& s, Font* f, float w) {
    if (s.empty()) return 0.f;
    StringFormat sf;
    RectF bb;
    g.MeasureString(s.c_str(), (INT)s.size(), f, RectF(0, 0, w, 4000), &sf, &bb);
    return bb.Height;
}

static void DrawGems(Graphics& g) {
    const float Y0 = 62.f, H = 604.f;
    const Color DARK(255, 20, 20, 24);
    if (g_gemCodes.empty()) {
        RectF r(24, Y0, 1232, H);
        FillRound(g, r, 10, C_PANEL); StrokeRound(g, r, 10, C_BORDER);
        TextWrap(g, L"The hidden-gem guides weren't found. Put the C4Trainer_gems folder next to C4Trainer.exe.",
                 F(17), RectF(r.X + 40, r.Y + 40, r.Width - 80, 200), C_MUTED);
        return;
    }
    const LevelInfo* other = nullptr;
    const LevelInfo* here = InLevel() ? CurrentLevel(&other) : nullptr;
    if (other) here = nullptr;
    const GemGuide& gd = g_guides[g_gemMode];

    // ---- Browser: where the data comes from, then levels grouped under their dimension ----
    RectF lp(24, Y0, 290, H);
    FillRound(g, lp, 10, C_PANEL); StrokeRound(g, lp, 10, C_BORDER);
    {
        std::wstring who = L"Data from " + (gd.author.empty() ? std::wstring(L"the Steam guides") : gd.author);
        std::wstring url = gd.url;   // show the end, which has the guide id: ".../filedetails/?id=2880721747"
        size_t sp = url.find(L"?id=");
        if (sp != std::wstring::npos) url = L"steamcommunity.com/..." + url.substr(sp);
        Text(g, who, F(13, true), RectF(lp.X + 16, Y0 + 10, lp.Width - 32, 20), C_MUTED);
        Text(g, url, F(11), RectF(lp.X + 16, Y0 + 29, lp.Width - 32, 16), C_FAINT);
        Pen line(C_BORDER, 1.f); g.DrawLine(&line, lp.X + 1, Y0 + 52, lp.X + lp.Width - 1, Y0 + 52);
    }
    // Grouped list: each dimension is a shaded heading bar ("2  The Hazardous Wastes"), its levels sit under it
    // aligned with the dimension name, the level code is on the right. Groups are spaced apart; the list scrolls by
    // pixels and is clipped to the panel, so it always runs to the bottom edge.
    const float TOPY = Y0 + 58, BOT = Y0 + H - 8, LX = lp.X + 8, LW = lp.Width - 24;
    const float HEAD_H = 28.f, ROW_H = 30.f, GROUP_GAP = 10.f, NAME_X = 36.f;
    int nRows = (int)g_gemRows.size();
    std::vector<float> rowY(nRows);
    float contentH = 0.f;
    for (int r = 0; r < nRows; r++) {
        if (g_gemRows[r].gem < 0 && r > 0) contentH += GROUP_GAP;
        rowY[r] = contentH;
        contentH += g_gemRows[r].gem < 0 ? HEAD_H : ROW_H;
    }
    const float viewH = BOT - TOPY;
    int selRow = 0;
    for (int r = 0; r < nRows; r++) if (g_gemRows[r].gem == g_gemSel) selRow = r;
    int headRow = selRow;
    while (headRow > 0 && g_gemRows[headRow].gem >= 0) headRow--;   // keep the level's dimension heading in view
    float selTop = (selRow - headRow <= 3) ? rowY[headRow] : rowY[selRow];
    float selBot = rowY[selRow] + ROW_H;
    if (selTop < g_gemScrollPx) g_gemScrollPx = selTop;
    if (selBot > g_gemScrollPx + viewH) g_gemScrollPx = selBot - viewH;
    g_gemScrollPx = std::max(0.f, std::min(g_gemScrollPx, std::max(0.f, contentH - viewH)));

    g_hitGemRow.assign(g_gemCodes.size(), RectF());
    g.SetClip(RectF(lp.X + 1, TOPY, lp.Width - 2, viewH));
    for (int r = 0; r < nRows; r++) {
        const GemRow& gr = g_gemRows[r];
        float y = TOPY + rowY[r] - g_gemScrollPx;
        float h = gr.gem < 0 ? HEAD_H : ROW_H;
        if (y + h < TOPY || y > BOT) continue;
        if (gr.gem < 0) {
            RectF band(LX, y, LW, HEAD_H - 2);
            FillRound(g, band, 6, C_FIELD);
            Text(g, gr.dim, F(13, true), RectF(LX + 10, y, NAME_X - 12, HEAD_H - 2), C_ACCENT);
            Text(g, gr.world, F(13, true), RectF(LX + NAME_X, y, LW - NAME_X - 8, HEAD_H - 2), C_TEXT);
            continue;
        }
        const std::string& code = g_gemCodes[gr.gem];
        RectF rr(LX, y + 1, LW, ROW_H - 2);
        if (y >= TOPY && y + h <= BOT) g_hitGemRow[gr.gem] = rr;
        else if (y + h > TOPY && y < BOT) g_hitGemRow[gr.gem] = rr;   // partly visible rows are still clickable
        bool sel = (gr.gem == g_gemSel), has = FindGem(g_gemMode, code) != nullptr;
        if (sel) {
            FillRound(g, rr, 6, C_SELBG);
            FillRound(g, RectF(rr.X + 1, rr.Y + 7, 3, rr.Height - 14), 1.5f, C_ACCENT);
        }
        Text(g, LevelName(code), F(15), RectF(rr.X + NAME_X, rr.Y, rr.Width - NAME_X - 60, rr.Height),
             !has ? C_FAINT : sel ? C_TEXT : C_MUTED);
        float codeW = TextW(g, W(code), F(12));
        Text(g, W(code), F(12), RectF(rr.X + rr.Width - codeW - 10, rr.Y, codeW + 4, rr.Height), sel ? C_ACCENT : C_FAINT);
        if (here && code == here->code) {   // the level being played: green dot before the code
            SolidBrush gb(C_GOOD); g.FillEllipse(&gb, rr.X + rr.Width - codeW - 24, rr.Y + rr.Height / 2 - 4, 8.f, 8.f);
        }
    }
    g.ResetClip();
    if (contentH > viewH) {   // scroll bar
        float bh = viewH * viewH / contentH, by = TOPY + viewH * g_gemScrollPx / contentH;
        FillRound(g, RectF(lp.X + lp.Width - 9, by, 3, bh), 1.5f, C_OFF);
    }

    // ---- Level card: title row, picture as large as fits, instructions + tips under it ----
    RectF rp(lp.X + lp.Width + 14, Y0, 1256 - (lp.X + lp.Width + 14), H);
    FillRound(g, rp, 10, C_PANEL); StrokeRound(g, rp, 10, C_BORDER);
    const float PAD = 16.f, TITLE_H = 36.f, GAP = 12.f;
    const std::string& code = g_gemCodes[g_gemSel];
    const GemEntry* e = CurGem();
    Bitmap* b = nullptr;
    int pi = 0;
    if (e && !e->imgs.empty()) { pi = g_gemPic % (int)e->imgs.size(); b = GemImage(e->imgs[pi]); }
    float aspect = b ? (float)b->GetWidth() / (float)b->GetHeight() : 16.f / 9.f;

    // text block height at a given width (instructions, then "name: tip" lines)
    auto textH = [&](float w) {
        if (!e) return 0.f;
        float h = MeasureWrap(g, e->text, F(16), w);
        for (auto& tip : e->tips) {
            float ww = TextW(g, tip.first + L": ", F(15, true));
            h += 8 + MeasureWrap(g, tip.second, F(15), w - ww);
        }
        return h;
    };
    // Text runs the full card width (fewest lines); the picture gets all the height that leaves, at its own
    // aspect (never cropped), centred. Title row and text use the card's full width.
    float maxW = rp.Width - 2 * PAD, imgTop = rp.Y + PAD + TITLE_H + GAP, bottom = rp.Y + rp.Height - PAD;
    float CX = rp.X + PAD;
    float th = textH(maxW);
    float ih = bottom - imgTop - (th > 0 ? th + GAP : 0.f);
    float iw = std::min(maxW, ih * aspect);
    ih = iw / aspect;
    float IX = rp.X + (rp.Width - iw) / 2;

    // title row: level name (+ "You're here"), Normal / N.Verted switch on the right
    RectF seg(CX + maxW - 200, rp.Y + PAD, 200, 34);
    FillRound(g, seg, 9, C_FIELD);
    for (int m = 0; m < 2; m++) {
        RectF s(seg.X + m * seg.Width / 2, seg.Y, seg.Width / 2, seg.Height);
        g_hitGemMode[m] = s;
        if (m == g_gemMode) FillRound(g, RectF(s.X + 3, s.Y + 3, s.Width - 6, s.Height - 6), 7, C_ACCENT);
        Text(g, m ? L"N.Verted" : L"Normal", F(14, true), s, m == g_gemMode ? DARK : C_MUTED, AL_CENTER);
    }
    {
        std::wstring name = LevelName(code);
        float nw = std::min(TextW(g, name, F(24, true)), seg.X - CX - 140);
        Text(g, name, F(24, true), RectF(CX, rp.Y + PAD, nw + 4, TITLE_H), C_TEXT);
        if (here && code == here->code) {
            RectF pill(CX + nw + 12, rp.Y + PAD + 7, 108, 22);
            FillRound(g, pill, 11, Color(255, 30, 60, 40));
            SolidBrush gb(C_GOOD); g.FillEllipse(&gb, pill.X + 10, pill.Y + 7, 8.f, 8.f);
            Text(g, L"You're here", F(13, true), RectF(pill.X + 22, pill.Y, pill.Width - 26, pill.Height), C_GOOD);
        }
    }

    RectF img(IX, imgTop, iw, ih);
    g_hitPicPrev = g_hitPicNext = RectF();
    if (!e) {
        FillRound(g, img, 8, C_FIELD);
        bool otherHas = FindGem(g_gemMode ^ 1, code) != nullptr;
        std::wstring msg = std::wstring(L"The ") + (g_gemMode ? L"N.Verted" : L"Normal") + L" guide has no entry for this level.";
        if (otherHas) msg += std::wstring(L"\n\n") + (g_padMode ? L"Press A" : L"Press Enter") + L" for the " + (g_gemMode ? L"Normal" : L"N.Verted") + L" one.";
        StringFormat sf; sf.SetAlignment(StringAlignmentCenter); sf.SetLineAlignment(StringAlignmentCenter);
        SolidBrush tb(C_MUTED);
        g.DrawString(msg.c_str(), (INT)msg.size(), F(17), RectF(img.X + 40, img.Y, img.Width - 80, img.Height), &sf, &tb);
    } else if (b) {
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        GraphicsPath clip; RoundPath(clip, img, 8);
        g.SetClip(&clip);
        g.DrawImage(b, img);
        g.ResetClip();
    } else {
        FillRound(g, img, 8, C_FIELD);
        Text(g, L"Picture missing", F(16), img, C_FAINT, AL_CENTER);
    }
    if (e && e->imgs.size() > 1) {   // previous / next picture + "1 / 2"
        for (int k = 0; k < 2; k++) {
            RectF c(k == 0 ? img.X + 12 : img.X + img.Width - 52, img.Y + img.Height / 2 - 20, 40, 40);
            (k == 0 ? g_hitPicPrev : g_hitPicNext) = c;
            SolidBrush cb(Color(190, 15, 17, 21)); g.FillEllipse(&cb, c);
            SolidBrush ab(C_TEXT); float mx = c.X + 20, my = c.Y + 20;
            PointF tri[3];
            if (k == 0) { tri[0] = { mx - 6, my }; tri[1] = { mx + 4, my - 8 }; tri[2] = { mx + 4, my + 8 }; }
            else { tri[0] = { mx + 6, my }; tri[1] = { mx - 4, my - 8 }; tri[2] = { mx - 4, my + 8 }; }
            g.FillPolygon(&ab, tri, 3);
        }
        std::wstring cnt = Num(pi + 1) + L" / " + Num((int)e->imgs.size());
        RectF pill(img.X + img.Width / 2 - 34, img.Y + img.Height - 36, 68, 24);
        FillRound(g, pill, 12, Color(190, 15, 17, 21));
        Text(g, cnt, F(13, true), pill, C_TEXT, AL_CENTER);
    }

    // instructions, then tips from the guide's comments (credited by name)
    if (e) {
        float ty = img.Y + img.Height + GAP;
        ty += TextWrap(g, e->text, F(16), RectF(CX, ty, maxW, bottom - ty), C_TEXT);
        for (auto& tip : e->tips) {
            ty += 8;
            if (ty > bottom - 16) break;
            std::wstring who = tip.first + L": ";
            float ww = TextW(g, who, F(15, true));
            Text(g, who, F(15, true), RectF(CX, ty, ww + 2, 21), C_ACCENT);
            ty += TextWrap(g, tip.second, F(15), RectF(CX + ww, ty + 1, maxW - ww, bottom - ty), C_MUTED);
        }
    }
}

// Guide-bar glyphs (controller and keyboard/mouse). Each returns its width; draw=false only measures.
enum { GL_DPAD, GL_DPAD_UD, GL_DPAD_LR, GL_FACE, GL_PAIR, GL_KEY, GL_ARROWS, GL_ARROWS_UD, GL_ARROWS_LR, GL_MOUSE };
static float Glyph(Graphics& g, int kind, const wchar_t* l1, const wchar_t* l2, Color tint, float x, float cy, bool draw) {
    const Color dim(255, 70, 76, 92);
    switch (kind) {
    case GL_FACE:   // round face button (A, X)
        if (draw) {
            SolidBrush b(C_FIELD); g.FillEllipse(&b, x, cy - 12, 24.f, 24.f);
            Pen p(tint, 1.6f); g.DrawEllipse(&p, x, cy - 12, 24.f, 24.f);
            Text(g, l1, F(13, true), RectF(x, cy - 12, 24, 24), tint, AL_CENTER);
        }
        return 24.f;
    case GL_PAIR: {  // two pills: LB RB
        if (draw)
            for (int i = 0; i < 2; i++) {
                RectF r(x + i * 38.f, cy - 10, 34, 20);
                FillRound(g, r, 6, C_FIELD); StrokeRound(g, r, 6, tint, 1.2f);
                Text(g, i == 0 ? l1 : l2, F(11, true), r, tint, AL_CENTER);
            }
        return 72.f;
    }
    case GL_KEY: {   // keyboard keycap with a label; l2 = optional second key (Q E)
        float w1 = std::max(26.f, TextW(g, l1, F(12, true)) + 12), w2 = l2 ? std::max(26.f, TextW(g, l2, F(12, true)) + 12) : 0.f;
        if (draw) {
            for (int i = 0; i < (l2 ? 2 : 1); i++) {
                RectF r(i == 0 ? x : x + w1 + 5, cy - 12, i == 0 ? w1 : w2, 24);
                FillRound(g, r, 5, C_FIELD); StrokeRound(g, r, 5, tint, 1.2f);
                SolidBrush sh(Color(255, 20, 22, 28)); g.FillRectangle(&sh, r.X + 4, r.Y + r.Height - 3, r.Width - 8, 1.5f);
                Text(g, i == 0 ? l1 : l2, F(12, true), r, tint, AL_CENTER);
            }
        }
        return w1 + (l2 ? 5 + w2 : 0.f);
    }
    case GL_ARROWS: case GL_ARROWS_UD: case GL_ARROWS_LR: {   // inverted-T arrow keys; the useful ones bright
        if (draw) {
            bool ud = (kind != GL_ARROWS_LR), lr = (kind != GL_ARROWS_UD);
            const float k = 11.f, gp = 2.f;
            struct K { float kx, ky; int dir; bool on; } ks[] = {
                { x + k + gp, cy - k - gp / 2, 0, ud }, { x, cy + gp / 2, 1, lr },
                { x + k + gp, cy + gp / 2, 2, ud }, { x + 2 * (k + gp), cy + gp / 2, 3, lr } };
            for (auto& q : ks) {
                Color c = q.on ? tint : dim;
                RectF r(q.kx, q.ky, k, k);
                FillRound(g, r, 2.5f, C_FIELD); StrokeRound(g, r, 2.5f, c, 1.f);
                SolidBrush tb(c); float mx = r.X + k / 2, my = r.Y + k / 2, s = 2.6f;
                PointF tri[3];
                if (q.dir == 0) { tri[0] = { mx, my - s }; tri[1] = { mx - s, my + s }; tri[2] = { mx + s, my + s }; }
                else if (q.dir == 2) { tri[0] = { mx, my + s }; tri[1] = { mx - s, my - s }; tri[2] = { mx + s, my - s }; }
                else if (q.dir == 1) { tri[0] = { mx - s, my }; tri[1] = { mx + s, my - s }; tri[2] = { mx + s, my + s }; }
                else { tri[0] = { mx + s, my }; tri[1] = { mx - s, my - s }; tri[2] = { mx - s, my + s }; }
                g.FillPolygon(&tb, tri, 3);
            }
        }
        return 37.f;
    }
    case GL_MOUSE: {
        if (draw) {
            RectF body(x + 2, cy - 12, 16, 24);
            FillRound(g, body, 8, C_FIELD); StrokeRound(g, body, 8, tint, 1.3f);
            Pen p(tint, 1.3f); g.DrawLine(&p, body.X + 8, body.Y + 1, body.X + 8, body.Y + 9);
            SolidBrush lb(tint); g.FillRectangle(&lb, body.X + 2.5f, body.Y + 2.5f, 4.5f, 6.f);   // left button
        }
        return 20.f;
    }
    default: {       // d-pad: a plus sign; the arms that do something are bright
        if (draw) {
            bool ud = (kind != GL_DPAD_LR), lr = (kind != GL_DPAD_UD);
            FillRound(g, RectF(x + 8, cy - 12, 8, 24), 2.f, ud ? tint : dim);
            FillRound(g, RectF(x, cy - 4, 24, 8), 2.f, lr ? tint : dim);
            SolidBrush c(C_PANEL); g.FillRectangle(&c, x + 10.5f, cy - 1.5f, 3.f, 3.f);
        }
        return 24.f;
    }
    }
}

// On keyboard/mouse, texts that name the A button name Enter instead (X is the X key either way).
static std::wstring ForInput(std::wstring s) {
    if (g_padMode) return s;
    for (const wchar_t* a : { L"Press A", L"press A", L"Use A" }) {
        std::wstring from(a), to = from.substr(0, from.size() - 1) + L"Enter";
        for (size_t p; (p = s.find(from)) != std::wstring::npos;) {
            size_t e = p + from.size();
            if (e < s.size() && iswalpha(s[e])) break;   // not a lone "A"
            s.replace(p, from.size(), to);
        }
    }
    return s;
}

struct GuideItem { int kind; const wchar_t* l1; const wchar_t* l2; Color tint; std::wstring what; };

// Only what works right now is listed, centred.
static void DrawGuideBar(Graphics& g, RectF bar, const std::vector<GuideItem>& items) {
    FillRound(g, bar, 10, C_PANEL);
    StrokeRound(g, bar, 10, C_BORDER);
    const float GAP_IN = 10.f, GAP_OUT = 40.f;
    float total = 0.f;
    for (auto& it : items)
        total += Glyph(g, it.kind, it.l1, it.l2, it.tint, 0, 0, false) + GAP_IN + TextW(g, it.what, F(15)) + GAP_OUT;
    total -= GAP_OUT;
    float x = bar.X + (bar.Width - total) / 2.f, cy = bar.Y + bar.Height / 2.f;
    for (auto& it : items) {
        x += Glyph(g, it.kind, it.l1, it.l2, it.tint, x, cy, true) + GAP_IN;
        float tw = TextW(g, it.what, F(15));
        Text(g, it.what, F(15), RectF(x, bar.Y, tw + 4, bar.Height), C_TEXT);
        x += tw + GAP_OUT;
    }
}

static void DrawFooter(Graphics& g) {
    const float Y = 640.f;
    bool pad = g_padMode;
    const wchar_t* aKey = pad ? L"A" : L"Enter";
    int faceKind = pad ? GL_FACE : GL_KEY;
    Color aTint = pad ? C_AGREEN : C_TEXT, xTint = pad ? C_XBLUE : C_TEXT;
    GuideItem pages = pad ? GuideItem{ GL_PAIR, L"LB", L"RB", C_TEXT, L"" } : GuideItem{ GL_KEY, L"Q", L"E", C_TEXT, L"" };
    bool toast = !g_toast.empty() && GetTickCount64() - g_toastAt < 2600;
    RectF bar(24, Y + 34, 1232, 38);
    std::vector<GuideItem> items;

    if (g_page == 1) {
        const GemEntry* e = CurGem();
        items.push_back({ pad ? GL_DPAD_UD : GL_ARROWS_UD, nullptr, nullptr, C_TEXT, L"Level" });
        if (e && e->imgs.size() > 1) items.push_back({ pad ? GL_DPAD_LR : GL_ARROWS_LR, nullptr, nullptr, C_TEXT, L"Picture" });
        items.push_back({ faceKind, aKey, nullptr, aTint, g_gemMode ? L"Show Normal" : L"Show N.Verted" });
        pages.what = L"Cheats"; items.push_back(pages);
        DrawGuideBar(g, bar, items);
        return;
    }

    // Line 1: what the selected option does (the row itself is highlighted above), or the last action's result
    const Row* r = g_flat.empty() ? nullptr : &g_secs[g_flat[g_sel].s].rows[g_flat[g_sel].r];
    if (toast) Text(g, ForInput(g_toast), F(16, true), RectF(28, Y, 1228, 28), C_ACCENT);
    else if (r) Text(g, ForInput(r->hint ? r->hint() : L""), F(16), RectF(28, Y, 1228, 28), C_MUTED);

    // Line 2: guide bar for the input in use
    bool disabled = r && DisabledReason(*r);
    bool hasSet = r && r->kind == K_VALUE && r->activate && !disabled;
    if (g_editing && r) {
        items.push_back({ pad ? GL_DPAD_LR : GL_ARROWS_LR, nullptr, nullptr, C_TEXT, L"Change" });
        if (hasSet) items.push_back({ faceKind, L"X", nullptr, xTint, L"Set" });
        items.push_back({ faceKind, aKey, nullptr, aTint, L"Done" });
    } else {
        items.push_back({ pad ? GL_DPAD : GL_ARROWS, nullptr, nullptr, C_TEXT, L"Move" });
        if (r && r->kind != K_INFO) {
            std::wstring aWhat = disabled ? L"Why it's off" : r->kind == K_TOGGLE ? L"On / off" : r->kind == K_VALUE ? L"Edit" : L"Press";
            items.push_back({ faceKind, aKey, nullptr, aTint, aWhat });
        }
        if (hasSet) items.push_back({ faceKind, L"X", nullptr, xTint, L"Set" });
        if (HasGems()) { pages.what = L"Hidden gems"; items.push_back(pages); }
    }
    DrawGuideBar(g, bar, items);
}

static void Paint(HDC hdc, int cw, int ch) {
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, cw, ch);
    HGDIOBJ old = SelectObject(mem, bmp);
    {
        Graphics g(mem);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        SolidBrush bg(C_BG);
        g.FillRectangle(&bg, 0, 0, cw, ch);
        g_scale = std::min(cw / DW, ch / DH);
        g_ox = (cw - DW * g_scale) / 2.f;
        g_oy = (ch - DH * g_scale) / 2.f;
        g.TranslateTransform(g_ox, g_oy);
        g.ScaleTransform(g_scale, g_scale);
        DrawHeader(g);
        if (g_page == 0) DrawSections(g); else DrawGems(g);
        DrawFooter(g);
    }
    BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static void Redraw() { InvalidateRect(g_hwnd, nullptr, FALSE); }

// Window icon: orange rounded square with a crate mark.
static HICON MakeAppIcon(int size) {
    Bitmap b(size, size, PixelFormat32bppARGB);
    {
        Graphics g(&b);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.Clear(Color(0, 0, 0, 0));
        float s = (float)size;
        FillRound(g, RectF(s * 0.06f, s * 0.06f, s * 0.88f, s * 0.88f), s * 0.2f, C_ACCENT);
        Pen p(Color(255, 30, 24, 20), s * 0.08f);
        p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
        g.DrawRectangle(&p, s * 0.28f, s * 0.28f, s * 0.44f, s * 0.44f);
        g.DrawLine(&p, s * 0.28f, s * 0.72f, s * 0.72f, s * 0.28f);
    }
    HICON h = nullptr;
    b.GetHICON(&h);
    return h;
}

// ---------------------------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------------------------
typedef DWORD(WINAPI* XInputGetState_t)(DWORD, XINPUT_STATE*);
static XInputGetState_t pXInputGetState = nullptr;

static void LoadXInput() {
    for (const wchar_t* dll : { L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll" }) {
        HMODULE m = LoadLibraryW(dll);
        if (m) {
            pXInputGetState = (XInputGetState_t)GetProcAddress(m, "XInputGetState");
            if (pXInputGetState) return;
        }
    }
}

static Row* CurRow() {
    if (g_sel < 0 || g_sel >= (int)g_flat.size()) return nullptr;
    return &g_secs[g_flat[g_sel].s].rows[g_flat[g_sel].r];
}
static void MoveSel(int d) {
    int n = (int)g_flat.size();
    if (n) g_sel = (g_sel + d + n) % n;
}
// Jump to the first row of the previous / next section (in reading order).
static void MoveSection(int d) {
    int n = (int)g_flat.size();
    if (!n) return;
    int curSec = g_flat[g_sel].s;
    if (d > 0) {
        int i = g_sel;
        for (int k = 0; k < n; k++) { i = (i + 1) % n; if (g_flat[i].s != curSec) { g_sel = i; return; } }
    } else {
        int i = g_sel;
        // first go to the start of this section, then to the start of the previous one
        while (i > 0 && g_flat[i - 1].s == curSec) i--;
        int prev = (i - 1 + n) % n;
        int ps = g_flat[prev].s;
        while (prev > 0 && g_flat[prev - 1].s == ps) prev--;
        g_sel = prev;
    }
}
static void Activate() {
    Row* r = CurRow();
    if (!r) return;
    const wchar_t* why = DisabledReason(*r);
    if (why) {
        Toast(wcscmp(why, L"Clock frozen") == 0 ? L"Turn off Freeze clock to change crate time" : L"Not available yet");
        return;
    }
    if (r->activate) r->activate();
    else if (r->adjust) Toast(L"Use left / right to change this value");
}
static void Adjust(int d) {
    Row* r = CurRow();
    if (!r || DisabledReason(*r)) return;
    if (r->adjust) r->adjust(d);
    else if (r->kind == K_TOGGLE && r->activate) r->activate();
}

// Controller scheme: the d-pad moves around the grid of options (up/down in a column, left/right between columns).
// A flips a toggle, presses a button, or starts / ends editing a value (left/right change it while editing).
// X sets a value that has a Set button.
static int ColOf(int fi) { return g_secs[g_flat[fi].s].column; }
static void MoveVert(int d) {
    g_editing = false;
    int i = g_sel + d;
    if (i >= 0 && i < (int)g_flat.size() && ColOf(i) == ColOf(g_sel)) g_sel = i;   // g_flat runs column by column
}
static void MoveHoriz(int d) {
    g_editing = false;
    if (g_flat.empty()) return;
    int col = ColOf(g_sel) + d;
    if (col < 0 || col > 2) return;
    bool rects = g_hitRow.size() == g_flat.size();
    float cy = rects ? g_hitRow[g_sel].Y + g_hitRow[g_sel].Height / 2 : 0.f;
    int best = -1; float bestD = 1e9f;
    for (int i = 0; i < (int)g_flat.size(); i++) {
        if (ColOf(i) != col) continue;
        float dd = rects ? fabsf(g_hitRow[i].Y + g_hitRow[i].Height / 2 - cy) : (best < 0 ? 0.f : 1e9f);
        if (dd < bestD) { bestD = dd; best = i; }
    }
    if (best >= 0) g_sel = best;
}
static void PressA() {
    Row* r = CurRow();
    if (!r) return;
    if (r->kind == K_VALUE && r->adjust && !DisabledReason(*r)) { g_editing = !g_editing; return; }
    g_editing = false;
    Activate();
}
static void PressX() {
    Row* r = CurRow();
    if (!r) return;
    if (r->kind == K_VALUE && r->activate) { g_editing = false; Activate(); return; }
    if (r->kind == K_VALUE) Toast(L"This value works as soon as you change it. No need to set it.");
    else Toast(L"X sets values. Use A here.");
}

// Page-aware input. Page 0 = cheats, page 1 = hidden gems (up/down level, left/right picture, A mode).
// Opening the gems page always shows the level being played (and its mode), even after browsing elsewhere.
static void ShowPage(int p) {
    if (p == 1 && !HasGems()) return;
    g_editing = false;
    if (p == 1 && g_page != 1) { g_gemAuto.clear(); GemFollowGame(); }
    g_page = p;
}
static void SwitchPage(int d) { ShowPage((g_page + 2 + d) % 2); }
static void OnDir(int dx, int dy) {
    if (g_page == 1) { if (dy) GemMove(dy); if (dx) GemPic(dx); return; }
    if (dy) MoveVert(dy);
    if (dx) { if (g_editing) Adjust(dx); else MoveHoriz(dx); }
}
static void OnA() { if (g_page == 1) GemToggleMode(); else PressA(); }
static void OnX() { if (g_page == 0) PressX(); }

struct Repeat { bool down = false; ULONGLONG next = 0; };
static Repeat g_rep[4];
static bool g_aDown = true, g_xDown = true, g_lbDown = true, g_rbDown = true;

static bool Edge(Repeat& r, bool now, ULONGLONG t) {
    if (!now) { r.down = false; return false; }
    if (!r.down) { r.down = true; r.next = t + 380; return true; }
    if (t >= r.next) { r.next = t + 90; return true; }
    return false;
}

static void PollPad() {
    if (!pXInputGetState) return;
    if (GetForegroundWindow() != g_hwnd) {          // never react to input meant for the game
        for (auto& r : g_rep) r.down = false;
        g_aDown = g_xDown = g_lbDown = g_rbDown = true;   // require a fresh press after focusing
        return;
    }
    XINPUT_STATE st{};
    bool any = false;
    WORD btn = 0;
    SHORT lx = 0, ly = 0;
    for (DWORD i = 0; i < 4; i++) {
        if (pXInputGetState(i, &st) == ERROR_SUCCESS) {
            any = true; btn |= st.Gamepad.wButtons;
            if (abs(st.Gamepad.sThumbLY) > abs(ly)) ly = st.Gamepad.sThumbLY;
            if (abs(st.Gamepad.sThumbLX) > abs(lx)) lx = st.Gamepad.sThumbLX;
        }
    }
    if (!any) { if (g_padMode) { g_padMode = false; Redraw(); } return; }
    const SHORT DZ = 16000;
    static bool seen = false;   // a controller is connected: start in controller mode once
    bool active = btn != 0 || abs(lx) > DZ || abs(ly) > DZ;
    if ((!seen || active) && !g_padMode) { g_padMode = true; Redraw(); }
    seen = true;
    ULONGLONG t = GetTickCount64();
    bool up = (btn & XINPUT_GAMEPAD_DPAD_UP) || ly > DZ;
    bool dn = (btn & XINPUT_GAMEPAD_DPAD_DOWN) || ly < -DZ;
    bool lf = (btn & XINPUT_GAMEPAD_DPAD_LEFT) || lx < -DZ;
    bool rt = (btn & XINPUT_GAMEPAD_DPAD_RIGHT) || lx > DZ;
    bool changed = false;
    if (Edge(g_rep[0], up, t)) { OnDir(0, -1); changed = true; }
    if (Edge(g_rep[1], dn, t)) { OnDir(0, +1); changed = true; }
    if (Edge(g_rep[2], lf, t)) { OnDir(-1, 0); changed = true; }
    if (Edge(g_rep[3], rt, t)) { OnDir(+1, 0); changed = true; }
    bool a = (btn & XINPUT_GAMEPAD_A) != 0;
    bool x = (btn & XINPUT_GAMEPAD_X) != 0;
    bool lb = (btn & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
    bool rb = (btn & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0;
    if (a && !g_aDown) { OnA(); changed = true; }
    if (x && !g_xDown) { OnX(); changed = true; }
    if (lb && !g_lbDown) { SwitchPage(-1); changed = true; }
    if (rb && !g_rbDown) { SwitchPage(+1); changed = true; }
    g_aDown = a; g_xDown = x; g_lbDown = lb; g_rbDown = rb;
    if (changed) Redraw();
}

static void UpdateFocus() {
    bool f = (GetForegroundWindow() == g_hwnd);
    if (f != g_set.trainer_focus) { g_set.trainer_focus = f; SaveSettings(); }
}

// Dark title bar on Windows 10/11 (ignored where unsupported, e.g. older Wine).
static void DarkTitleBar(HWND h) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT(WINAPI* SetAttr_t)(HWND, DWORD, LPCVOID, DWORD);
    SetAttr_t set = (SetAttr_t)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (set) { BOOL on = TRUE; set(h, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &on, sizeof(on)); }
}

// ---------------------------------------------------------------------------------------------
// Window
// ---------------------------------------------------------------------------------------------
static const DWORD STYLE = WS_OVERLAPPEDWINDOW;

// Normal window: 16:9 client, 1280x720 at 1080p, scaled with the screen, at most 95% of the work area.
static RECT NormalWindowRect() {
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int sw = wa.right - wa.left, sh = wa.bottom - wa.top;
    float scale = std::max(0.5f, std::min(2.5f, GetSystemMetrics(SM_CYSCREEN) / 1080.0f));
    int cw = (int)(1280 * scale), chh = (int)(720 * scale);
    RECT fr{ 0, 0, 0, 0 };
    AdjustWindowRect(&fr, STYLE, FALSE);
    int bw = fr.right - fr.left, bh = fr.bottom - fr.top;
    if (cw + bw > sw * 0.95f) { cw = (int)(sw * 0.95f) - bw; chh = cw * 9 / 16; }
    if (chh + bh > sh * 0.95f) { chh = (int)(sh * 0.95f) - bh; cw = chh * 16 / 9; }
    int x = wa.left + (sw - cw - bw) / 2, y = wa.top + (sh - chh - bh) / 2;
    return RECT{ x, y, x + cw + bw, y + chh + bh };
}
// Handheld mode: borderless, exactly the picked resolution, at the top-left of the screen.
static DWORD CurStyle() { return g_handheld ? WS_POPUP : STYLE; }
static RECT CurWindowRect() {
    if (!g_handheld) return NormalWindowRect();
    return RECT{ 0, 0, kHandheld[g_handheld].w, kHandheld[g_handheld].h };
}
static void ApplyWindowMode() {
    if (!g_hwnd) return;
    RECT r = CurWindowRect();
    SetWindowLongPtrW(g_hwnd, GWL_STYLE, CurStyle() | WS_VISIBLE);
    SetWindowPos(g_hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    Toast(g_handheld ? L"Handheld mode: " + Num(kHandheld[g_handheld].w) + L" x " + Num(kHandheld[g_handheld].h)
                     : std::wstring(L"Handheld mode: off"));
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE:
        g_hwnd = h;
        SetTimer(h, 1, 250, nullptr);
        SetTimer(h, 2, 16, nullptr);
        FindGame(); ReadStatus();
        return 0;
    case WM_ACTIVATE:
        UpdateFocus();
        return 0;
    case WM_TIMER:
        if (w == 1) {
            FindGame(); ReadStatus(); UpdateFocus(); GemFollowGame();
            static int hb = 0;
            if (++hb >= 4) { hb = 0; g_beat++; SaveSettings(); }
            Redraw();
        } else PollPad();
        return 0;
    case WM_KEYDOWN:
        g_padMode = false;
        switch (w) {
        case VK_UP: OnDir(0, -1); break;
        case VK_DOWN: OnDir(0, +1); break;
        case VK_LEFT: OnDir(-1, 0); break;
        case VK_RIGHT: OnDir(+1, 0); break;
        case VK_RETURN: case VK_SPACE: OnA(); break;
        case 'X': OnX(); break;
        case 'Q': case VK_PRIOR: SwitchPage(-1); break;
        case 'E': case VK_NEXT: SwitchPage(+1); break;
        case VK_TAB: if (g_page == 0) { g_editing = false; MoveSection(GetKeyState(VK_SHIFT) < 0 ? -1 : +1); } break;
        }
        Redraw();
        return 0;
    case WM_LBUTTONDOWN: {
        g_padMode = false;
        float px = ((SHORT)LOWORD(l) - g_ox) / g_scale, py = ((SHORT)HIWORD(l) - g_oy) / g_scale;
        for (int i = 0; i < 2; i++)
            if (g_hitTab[i].Contains(px, py)) { ShowPage(i); Redraw(); return 0; }
        if (g_page == 1) {
            for (int m = 0; m < 2; m++) if (g_hitGemMode[m].Contains(px, py) && g_gemMode != m) { g_gemMode = m; g_gemPic = 0; }
            if (g_hitPicPrev.Width > 0 && g_hitPicPrev.Contains(px, py)) GemPic(-1);
            else if (g_hitPicNext.Width > 0 && g_hitPicNext.Contains(px, py)) GemPic(+1);
            for (size_t i = 0; i < g_hitGemRow.size(); i++)
                if (g_hitGemRow[i].Width > 0 && g_hitGemRow[i].Contains(px, py) && (int)i != g_gemSel) { g_gemSel = (int)i; g_gemPic = 0; }
            Redraw();
            return 0;
        }
        for (size_t i = 0; i < g_hitRow.size() && i < g_flat.size(); i++) {
            if (!g_hitRow[i].Contains(px, py)) continue;
            if ((int)i != g_sel) g_editing = false;
            g_sel = (int)i;
            Row& r = *CurRow();
            if (r.kind == K_VALUE) {
                if (g_hitApply[i].Width > 0 && g_hitApply[i].Contains(px, py)) Activate();
                else if (g_hitMinus[i].Contains(px, py)) Adjust(-1);
                else if (g_hitPlus[i].Contains(px, py)) Adjust(+1);
            } else if (r.kind != K_INFO) {
                Activate();
            }
            break;
        }
        Redraw();
        return 0;
    }
    case WM_MOUSEMOVE: {   // a real mouse move (not jitter) switches the guide to keyboard + mouse
        static int lx0 = -1, ly0 = -1;
        int mx = (SHORT)LOWORD(l), my = (SHORT)HIWORD(l);
        if (lx0 >= 0 && (abs(mx - lx0) > 8 || abs(my - ly0) > 8) && g_padMode) { g_padMode = false; Redraw(); }
        if (lx0 < 0 || abs(mx - lx0) > 8 || abs(my - ly0) > 8) { lx0 = mx; ly0 = my; }
        return 0;
    }
    case WM_MOUSEWHEEL:
        g_padMode = false;
        g_editing = false;
        if (g_page == 1) GemMove(GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : +1);
        else MoveSel(GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : +1);
        Redraw();
        return 0;
    case WM_SIZING: {   // keep the client area 16:9
        RECT* r = (RECT*)l;
        RECT fr{ 0, 0, 0, 0 };
        AdjustWindowRect(&fr, STYLE, FALSE);
        int bw = fr.right - fr.left, bh = fr.bottom - fr.top;
        int cw = r->right - r->left - bw, chh = r->bottom - r->top - bh;
        if (w == WMSZ_TOP || w == WMSZ_BOTTOM) cw = chh * 16 / 9; else chh = cw * 9 / 16;
        if (w == WMSZ_TOP || w == WMSZ_TOPLEFT || w == WMSZ_TOPRIGHT) r->top = r->bottom - chh - bh; else r->bottom = r->top + chh + bh;
        if (w == WMSZ_LEFT || w == WMSZ_TOPLEFT || w == WMSZ_BOTTOMLEFT) r->left = r->right - cw - bw; else r->right = r->left + cw + bw;
        return TRUE;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mi = (MINMAXINFO*)l;
        RECT fr{ 0, 0, 640, 360 };
        AdjustWindowRect(&fr, STYLE, FALSE);
        mi->ptMinTrackSize.x = fr.right - fr.left;
        mi->ptMinTrackSize.y = fr.bottom - fr.top;
        if (g_handheld) {   // let handheld mode be larger than the screen Windows reports (Game Mode)
            mi->ptMaxTrackSize.x = mi->ptMaxSize.x = 16384;
            mi->ptMaxTrackSize.y = mi->ptMaxSize.y = 16384;
        }
        return 0;
    }
    case WM_SIZE:
        Redraw();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        if (cr.right > 0 && cr.bottom > 0) Paint(dc, cr.right, cr.bottom);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DESTROY:
        if (!g_modDir.empty()) DeleteFileW(StatePath().c_str());   // trainer closed -> all cheats off
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetProcessDPIAware();
    GdiplusStartupInput gsi;
    ULONG_PTR gtoken = 0;
    GdiplusStartup(&gtoken, &gsi, nullptr);
    LoadFonts();
    LoadXInput();
    BuildRows();
    LoadGems();

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"C4Trainer";
    wc.hIcon = MakeAppIcon(64);
    RegisterClassW(&wc);

    LoadTrainerIni();
    RECT wr = CurWindowRect();
    HWND h = CreateWindowExW(0, L"C4Trainer", L"C4 Trainer - Crash Bandicoot 4", CurStyle(),
                             wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top,
                             nullptr, nullptr, inst, nullptr);
    DarkTitleBar(h);
    HICON hSmall = MakeAppIcon(32);
    SendMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)hSmall);
    ShowWindow(h, show);
    UpdateWindow(h);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    GdiplusShutdown(gtoken);
    return 0;
}
