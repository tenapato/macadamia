// SPDX-License-Identifier: GPL-2.0-or-later
#include "bbport_overlay.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#ifndef _WIN32
#include <unistd.h>
#endif
#include <array>
#include <filesystem>
#ifdef __ANDROID__
#include <android/log.h>
#include <jni.h>
#endif
#include <fstream>
#include <functional>
#include <mutex>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>
#include <unordered_map>
#include "bbport_settings.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "imgui_internal.h"
#include "sdl_window.h"
#include "stb_image.h"
#include "video_core/renderer_vulkan/vk_framegen.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/sotc_event.h"
#include "video_core/sotc_fps_cap.h"
#include "video_core/sotc_live.h"
#include "video_core/sotc_stats.h"
#include "video_core/sotc_ui_lang.h"

extern Frontend::WindowSDL* g_window;
static const Vulkan::Instance* s_instance = nullptr;
// sotc: the volume of the runtime's audio output (src/runtime_audio.c); weak, so builds without the
// runtime (tests) still link.
extern "C" __attribute__((weak)) void runtime_audio_set_volume_percent(int pct);
extern "C" __attribute__((weak)) int runtime_audio_volume_percent(void);
extern "C" __attribute__((weak)) int runtime_rumble_enabled(void);
extern "C" __attribute__((weak)) void runtime_rumble_set(int on);

// DejaVu Sans (Cyrillic), embedded (third_party/fonts, Bitstream Vera license).
#ifdef _WIN32
asm(".section .rdata,\"dr\"\n"
    ".balign 16\n"
    ".global bb_font_ttf\n"
    "bb_font_ttf:\n"
    ".incbin \"" BB_FONT_PATH
    "\"\n"
    ".global bb_font_ttf_end\n"
    "bb_font_ttf_end:\n"
    ".text\n");
#else
asm(".section .rodata\n"
    ".balign 16\n"
    ".hidden bb_font_ttf\n"
    ".global bb_font_ttf\n"
    "bb_font_ttf:\n"
    ".incbin \"" BB_FONT_PATH
    "\"\n"
    ".hidden bb_font_ttf_end\n"
    ".global bb_font_ttf_end\n"
    "bb_font_ttf_end:\n"
    ".previous\n");
#endif
extern "C" const unsigned char bb_font_ttf[];
extern "C" const unsigned char bb_font_ttf_end[];

extern "C" void runtime_restart(void);  // bb-probe (probe.c)

namespace BbOverlay {

namespace {

std::mutex imgui_mutex;                // the ImGui context: window thread (input) and present thread
std::atomic<bool> initialized{false};  // the ImGui context exists (the input thread asks)
std::atomic<bool> menu_open{false};
// sotc: the quick drawer (the side menu, as the Eden emulator's): open, and the slide (0 closed,
// 1 open).
std::atomic<bool> drawer_open{false};
std::atomic<float> drawer_anim{0.0f};
bool dirty = false;  // settings changed while open: saved on close
// The game's text dialog (SetTextEntry), guarded by imgui_mutex.
bool text_entry_active = false;
std::string text_entry_prompt, text_entry_text;
// The game's save/load slot list (OpenSaveList), guarded by imgui_mutex.
bool list_active = false;
std::string list_title;
std::vector<std::string> list_items;
// sotc: each save's picture (icon0.png of its sce_sys), shown to the left of its text as in the
// PS4 and shadPS4 lists. Loaded once per file, kept for the session.
std::vector<std::string> list_icons, pending_icons;
std::unordered_map<std::string, ImTextureData*> icon_textures;

ImTextureData* IconTexture(const std::string& path) {
    if (path.empty()) {
        return nullptr;
    }
    if (const auto it = icon_textures.find(path); it != icon_textures.end()) {
        return it->second;
    }
    ImTextureData* tex = nullptr;
    int w = 0, h = 0, n = 0;
    if (unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &n, 4)) {
        tex = IM_NEW(ImTextureData)();
        tex->Create(ImTextureFormat_RGBA32, w, h);
        std::memcpy(tex->GetPixels(), pixels, size_t(w) * h * 4);
        stbi_image_free(pixels);
        ImGui::RegisterUserTexture(tex);
    }
    icon_textures[path] = tex;
    return tex;
}
int list_selected = 0, list_result = -1;
int list_confirm = -1;  // item waiting for the delete confirmation, or -1
int list_first_deletable = 0;
bool list_scroll = false, list_stick_down = false, list_stick_up = false;
float base_scale = 1.0f;

// Present rate for the FPS counter.
std::chrono::steady_clock::time_point last_present{};
float frame_ms_avg = 0.0f;

// sotc: the settings menu is Bloodborne's; the SotC port shows only the game's dialogs
// (BB_OVERLAY_MENU=1 opens the menu anyway).
bool MenuAllowed() {
    const char* v = std::getenv("BB_OVERLAY_MENU");
    if (v && v[0] == '0') return false;
    return true;
}

void SetOpen(bool value) {
    if (menu_open.exchange(value) == value) {
        return;
    }
    // sotc: the drawer and the full menu are never open at the same time.
    if (value) {
        drawer_open.store(false, std::memory_order_relaxed);
    }
    SotcEvent::Log("KEY", "%s",
                   value ? SotcUi::T("Menu do jogo aberto", "In-game menu opened")
                         : SotcUi::T("Menu do jogo fechado", "In-game menu closed"));
    ImGui::GetIO().MouseDrawCursor = value;
    if (!value && dirty) {
        dirty = false;
        BbSettings::Save();
    }
}

// sotc: a short message at the top of the screen (F8: the frame generation mode): its text
// (under imgui_mutex) and until when, in steady clock milliseconds.
std::string toast_text;
std::atomic<long long> toast_until_ms{0};

// sotc: when the last game flip came (steady clock milliseconds), kept by LoadingShown.
std::atomic<long long> last_flip_ms{0};

long long NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool ToastShown() {
    return NowMs() < toast_until_ms.load(std::memory_order_relaxed);
}

// sotc: the performance overlay (show_fps=1 in sotc.ini, or SOTC_FPS / SOTC_OVERLAY=1; F10
// toggles it). History of present intervals (one per game flip), present thread only.
constexpr int kHistory = 240;
float frame_hist[kHistory]{};
int hist_pos = 0, hist_count = 0;
uint64_t session_frames = 0, session_late = 0, session_stutters = 0;
std::atomic<bool> overlay_on{[] {
    if (const char* v = std::getenv("SOTC_OVERLAY")) {
        return v[0] != '0';
    }
    return std::getenv("SOTC_FPS") != nullptr;
}()};

// Frame time the game aims for: 33.3 ms (30 FPS) or 16.7 ms (60 FPS), from the median.
float TargetMs() {
    if (hist_count < 8) {
        return 33.3f;
    }
    float sorted[kHistory];
    std::copy(frame_hist, frame_hist + hist_count, sorted);
    std::nth_element(sorted, sorted + hist_count / 2, sorted + hist_count);
    return sorted[hist_count / 2] < 25.0f ? 16.7f : 33.3f;
}

bool OverlayOn() {
    return BbSettings::Get().show_fps || overlay_on.load(std::memory_order_relaxed);
}

void RecordFrame(float ms) {
    frame_hist[hist_pos] = ms;
    hist_pos = (hist_pos + 1) % kHistory;
    hist_count = std::min(hist_count + 1, kHistory);
    ++session_frames;
    if (ms > TargetMs() * 1.1f) {
        ++session_late;
    }
    if (ms > 50.0f) {
        ++session_stutters;
    }
}

float PixelDensity(SDL_WindowID id) {
    SDL_Window* window = SDL_GetWindowFromID(id);
    const float density = window ? SDL_GetWindowPixelDensity(window) : 1.0f;
    return density > 0.0f ? density : 1.0f;
}

// sotc: the launcher's settings file (SOTC_LAUNCHER_SETTINGS, user/launcher_settings.json), so what
// is changed in the menu is also the launcher's choice next time. Values are handled as raw JSON
// ("\"60\"", true); a key the file does not have yet is added at its end.
std::filesystem::path LauncherSettingsPath() {
#ifdef _WIN32
    const wchar_t* wpath = _wgetenv(L"SOTC_LAUNCHER_SETTINGS");
    return wpath ? std::filesystem::path{wpath} : std::filesystem::path{};
#else
    const char* cpath = std::getenv("SOTC_LAUNCHER_SETTINGS");
    return cpath ? std::filesystem::path{cpath} : std::filesystem::path{};
#endif
}

std::string ReadLauncherSettings() {
    const auto path = LauncherSettingsPath();
    if (path.empty()) {
        return {};
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::regex LauncherSettingRegex(const char* key) {
    return std::regex("(\"" + std::string(key) + "\"\\s*:\\s*)(\"[^\"]*\"|true|false|-?[0-9.]+)");
}

std::mutex settings_mutex;                                   // the cache, the snapshot and the file
std::unordered_map<std::string, std::string> setting_cache;  // raw values, as last read or written
std::string start_settings;                                  // the file as the game started
bool start_read = false;

std::string RawFrom(const std::string& text, const char* key) {
    std::smatch m;
    return std::regex_search(text, m, LauncherSettingRegex(key)) ? m[2].str() : std::string{};
}

void SnapshotStartLocked() {
    if (!start_read) {
        start_settings = ReadLauncherSettings();
        start_read = true;
    }
}

// The raw JSON value of a key now, or "" when the file does not have it.
std::string SettingRaw(const char* key) {
    std::scoped_lock lock{settings_mutex};
    if (const auto it = setting_cache.find(key); it != setting_cache.end()) {
        return it->second;
    }
    return setting_cache[key] = RawFrom(ReadLauncherSettings(), key);
}

// The raw JSON value the game started with: a ◆ setting differs from it until the game restarts.
std::string StartRaw(const char* key) {
    std::scoped_lock lock{settings_mutex};
    SnapshotStartLocked();
    return RawFrom(start_settings, key);
}

std::string Unquote(const std::string& v) {
    return v.size() >= 2 && v.front() == '"' ? v.substr(1, v.size() - 2) : v;
}

// The value of a key (a string without its quotes), or "" when it is not in the file.
std::string LoadLauncherSetting(const char* key) {
    return Unquote(SettingRaw(key));
}

// Settings the launcher's play modes set: changing one by hand makes the mode Custom, as in the
// launcher (else the mode would put its own value back).
bool PlayModeKey(std::string_view key) {
    static constexpr std::string_view keys[] = {"neo",           "fps_mode",       "textures",     "af16",
                                                "upscaler",      "sharpness",      "vram_use",     "dlss_mode",
                                                "grass_shadows", "grass_distance", "grass_height", "weed_distance",
                                                "weed_height",   "grass_fade",     "grass_detail"};
    return std::find(std::begin(keys), std::end(keys), key) != std::end(keys);
}

void WriteSetting(std::string& text, const std::string& key, const std::string& json_value) {
    std::smatch m;
    if (std::regex_search(text, m, LauncherSettingRegex(key.c_str()))) {
        text = m.prefix().str() + m[1].str() + json_value + m.suffix().str();
        return;
    }
    const size_t end = text.rfind('}');
    if (end == std::string::npos || end == 0) {
        return;
    }
    const size_t last = text.find_last_not_of(" \t\r\n", end - 1);
    if (last == std::string::npos) {
        return;
    }
    const bool empty = text[last] == '{';
    text.insert(last + 1, std::string(empty ? "" : ",") + "\n  \"" + key + "\": " + json_value);
}

void SaveLauncherSetting(const char* key, const std::string& json_value) {
    std::scoped_lock lock{settings_mutex};
    SnapshotStartLocked();
    setting_cache[key] = json_value;
    std::string text = ReadLauncherSettings();
    if (text.empty()) {
        return;
    }
    WriteSetting(text, key, json_value);
    if (PlayModeKey(key)) {
        const std::string mode = RawFrom(text, "play_mode");
        if (!mode.empty() && mode != "\"custom\"") {
            WriteSetting(text, "play_mode", "\"custom\"");
            setting_cache["play_mode"] = "\"custom\"";
        }
    }
    std::ofstream out(LauncherSettingsPath(), std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    // sotc (#467): a read-only settings file used to fail here silently; say so once.
    static bool warned = false;
    if (!out && !warned) {
        warned = true;
        SotcEvent::Log("MENU",
                       SotcUi::T("Não foi possível salvar a configuração em %s (pasta somente leitura?)",
                                 "Could not save the setting to %s (read-only folder?)"),
                       LauncherSettingsPath().string().c_str());
    }
}

// sotc: SOTC_LOD_POOL_LOW at start (8 when unset): the page pool switch of texture level "High".
int EnvPoolLow() {
    static const int value = [] {
        const char* v = std::getenv("SOTC_LOD_POOL_LOW");
        return v ? std::atoi(v) : 8;
    }();
    return value;
}

// sotc: texture level (#235): 0 off; 1 high, with the page pool switch (coarser mips while the
// game's page pool is low, sotc_lod_stats.h); 2 maximum, without it. Applies at once
// (sotc_live.h) and is kept as the launcher's choice.
void SetTextureLevel(int level) {
    SotcLive::lod_linger.store(level > 0 ? 1 : 0, std::memory_order_relaxed);
    SotcLive::lod_pool_low.store(level == 2 ? 0 : (EnvPoolLow() > 0 ? EnvPoolLow() : 8), std::memory_order_relaxed);
    const char* keys[] = {"\"off\"", "\"high\"", "\"max\""};
    SaveLauncherSetting("textures", keys[level]);
    const char* names[] = {SotcUi::T("Desligada", "Off"), SotcUi::T("Alta", "High"), SotcUi::T("Máxima", "Maximum")};
    SotcEvent::Log("MENU", SotcUi::T("Qualidade das texturas: %s", "Texture quality: %s"), names[level]);
}

// sotc: the FPS mode now: 0 = 30 (the game's cap), 1 = 60, 2 = unlimited.
int FpsMode() {
    static const int env_limit = [] {
        const char* v = std::getenv("SOTC_FPS_LIMIT");
        return v ? std::atoi(v) : 0;
    }();
    if (!SotcFpsCap::uncapped.load(std::memory_order_relaxed)) {
        return 0;
    }
    const int live_limit = SotcFpsCap::limit_fps.load(std::memory_order_relaxed);
    return (live_limit >= 0 ? live_limit : env_limit) > 0 ? 1 : 2;
}

const char* FpsModeName(int mode) {
    const char* names[] = {SotcUi::T("FPS travados em 30", "FPS capped at 30"),
                           SotcUi::T("FPS travados em 60", "FPS capped at 60"),
                           SotcUi::T("FPS ilimitados", "FPS unlimited")};
    return names[mode];
}

// sotc: FPS mode 0 = 30 (the game's cap), 1 = 60, 2 = unlimited, as the launcher's.
void SetFpsMode(int mode) {
    if (mode > 0) {
        SotcFpsCap::limit_fps.store(mode == 1 ? 60 : 0, std::memory_order_relaxed);
    }
    if ((mode > 0) != SotcFpsCap::uncapped.load(std::memory_order_relaxed)) {
        SotcFpsCap::Toggle();
    }
    const char* keys[] = {"\"30\"", "\"60\"", "\"unlimited\""};
    SaveLauncherSetting("fps_mode", keys[mode]);
    const char* names[] = {"30", "60", SotcUi::T("ilimitado", "unlimited")};
    SotcEvent::Log("MENU", "FPS: %s", names[mode]);
}

// sotc: upscaler 0 = FSR 1, 1 = bilinear; applied at the next frame (vk_presenter.cpp).
void SetUpscaler(int mode) {
    SotcLive::fsr1.store(mode == 0 ? 1 : 0, std::memory_order_relaxed);
    SaveLauncherSetting("upscaler", mode == 0 ? "\"fsr1\"" : "\"bilinear\"");
    SotcEvent::Log("MENU", "Upscaler: %s", mode == 0 ? "FSR 1" : "Bilinear");
}

// sotc: RCAS sharpening 0 high, 1 medium, 2 low, 3 off (the launcher's SHARPNESS values).
constexpr int RcasValues[] = {0, 250, 600, -2};
void SetRcas(int mode) {
    SotcLive::rcas.store(RcasValues[mode], std::memory_order_relaxed);
    const char* keys[] = {"\"0\"", "\"250\"", "\"600\"", "\"off\""};
    SaveLauncherSetting("sharpness", keys[mode]);
    const char* names[] = {SotcUi::T("Alta", "High"), SotcUi::T("Média", "Medium"), SotcUi::T("Baixa", "Low"),
                           SotcUi::T("Desligada", "Off")};
    SotcEvent::Log("MENU", SotcUi::T("Nitidez (RCAS): %s", "Sharpening (RCAS): %s"), names[mode]);
}

// sotc: the values the live settings show now: the live one, or the one the game started with.
// The full menu and the quick drawer show the same values.
int RcasNow() {
    static const int env_rcas = [] {
        const char* on = std::getenv("BB_RCAS");
        if (on && on[0] == '0') {
            return -2;
        }
        const char* v = std::getenv("BB_RCAS_ATTENUATION");
        return v ? std::atoi(v) : 250;
    }();
    const int live = SotcLive::rcas.load(std::memory_order_relaxed);
    const int now = live != -1 ? live : env_rcas;
    for (int i = 0; i < 4; ++i) {
        if (RcasValues[i] == now) {
            return i;
        }
    }
    return 1;
}

// sotc: the texture level now: 0 off, 1 high, 2 maximum.
int TextureLevelNow() {
    static const int env_linger = [] {
        const char* v = std::getenv("SOTC_LOD_LINGER");
        return v ? std::atoi(v) : 0;
    }();
    const int linger = SotcLive::lod_linger.load(std::memory_order_relaxed);
    const int low = SotcLive::lod_pool_low.load(std::memory_order_relaxed);
    if ((linger >= 0 ? linger : env_linger) <= 0) {
        return 0;
    }
    return (low >= 0 ? low : EnvPoolLow()) > 0 ? 1 : 2;
}

// sotc: the far shadows now: 0 off, 1 on.
int ShadowReuseNow() {
    static const int env_reuse = [] {
        const char* v = std::getenv("SOTC_SHADOW_REUSE");
        if (!v) {
            return 0;
        }
        if (v[0] == 'a') {
            return s_instance && s_instance->GetVendorID() == 0x10DE ? 1 : 0;
        }
        return v[0] == '0' ? 0 : 1;
    }();
    const int live = SotcLive::shadow_reuse.load(std::memory_order_relaxed);
    return (live >= 0 ? live : env_reuse) > 0 ? 1 : 0;
}

// sotc: the upscaler now: 0 FSR 1, 1 bilinear.
int UpscalerNow() {
    const int live = SotcLive::fsr1.load(std::memory_order_relaxed);
    if (live >= 0) {
        return live != 0 ? 0 : 1;
    }
    static const int env_fsr1 = [] {
        const char* v = std::getenv("BB_FSR1");
        return v ? std::atoi(v) : 0;
    }();
    return env_fsr1 != 0 ? 0 : 1;
}

// ---- the settings menu (F1 / Insert / L3+R3) ------------------------------------------------------
// sotc: laid out like ZooT-PC's menu: tabs at the top (Q/E, L1/R1), rows with their value between
// arrows (up/down choose, left/right change), help for the chosen row on the right and the keys at
// the bottom, in the game's colours (weathered stone, cloudy sky, sand, aged gold). What can change
// while playing applies at once; what the game reads at start (marked ◆) is saved in the launcher's
// settings and a band asks for a restart. SOTC_MENU_CLASSIC is not needed: every setting of the old
// menu is here.

// The menu's language: the launcher's (SOTC_UI_LANG), switchable in the Game tab.
enum MenuLang { kLangPt, kLangEn, kLangEs, kLangZh, kLangKo, kLangRu, kLangCount };
constexpr const char* kLangCodes[kLangCount] = {"pt", "en", "es", "zh", "ko", "ru"};
std::atomic<int> menu_lang{-1};

int LangFromCode(std::string_view code) {
    for (int i = 0; i < kLangCount; ++i) {
        if (code.substr(0, 2) == kLangCodes[i]) {
            return i;
        }
    }
    return kLangEn;
}

int MenuLanguage() {
    int lang = menu_lang.load(std::memory_order_relaxed);
    if (lang < 0) {
        const char* v = std::getenv("SOTC_UI_LANG");
        lang = LangFromCode(v ? v : "en");
        menu_lang.store(lang, std::memory_order_relaxed);
    }
    return lang;
}

// Spanish, Chinese, Korean and Russian texts, looked up by the Portuguese one (as the launcher's
// sotc_i18n.py); generated by tools/gen_menu_text.py, a missing one falls back to English.
struct MenuText {
    const char* pt;
    const char* es;
    const char* zh;
    const char* ko;
    const char* ru;
};
#include "bbport_menu_text.inc"

const char* L(const char* pt, const char* en) {
    const int lang = MenuLanguage();
    if (lang == kLangPt) {
        return pt;
    }
    if (lang == kLangEn) {
        return en;
    }
    static const std::unordered_map<std::string_view, const MenuText*> table = [] {
        std::unordered_map<std::string_view, const MenuText*> map;
        for (const MenuText& t : kMenuText) {
            map.emplace(t.pt, &t);
        }
        return map;
    }();
    const auto it = table.find(pt);
    if (it == table.end()) {
        return en;
    }
    const char* text = lang == kLangEs   ? it->second->es
                       : lang == kLangZh ? it->second->zh
                       : lang == kLangKo ? it->second->ko
                                         : it->second->ru;
    return text && *text ? text : en;
}

// Chinese and Korean need glyphs DejaVu Sans does not have: Windows' own fonts are merged into the
// menu font when one of these languages is chosen (ImGui 1.92 loads glyphs as they are drawn).
bool cjk_font_loaded = false;
void EnsureCjkFont() {
    const int lang = MenuLanguage();
#ifdef __ANDROID__
    static bool logged = false;
    if (!logged) {
        logged = true;
        __android_log_print(ANDROID_LOG_INFO, "SotC-RT", "SOTC menu language %d", lang);
    }
#endif
    if (cjk_font_loaded || (lang != kLangZh && lang != kLangKo)) {
        return;
    }
    cjk_font_loaded = true;
#ifdef _WIN32
    const char* windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    for (const char* file : {"msyh.ttc", "malgun.ttf", "simsun.ttc"}) {
        std::error_code ec;
        if (std::filesystem::exists(fonts + file, ec)) {
            ImFontConfig config;
            config.MergeMode = true;
            ImGui::GetIO().Fonts->AddFontFromFileTTF((fonts + file).c_str(), 18.0f, &config);
        }
    }
#elif defined(__ANDROID__)
    // sotc-android: the launcher copies a TrueType font with the menu's Chinese or Korean
    // characters (made from Noto Sans CJK, whose CFF2 outlines stb_truetype cannot read).
    const char* env_font = std::getenv("SOTC_CJK_FONT");
    const char* file = env_font ? env_font : "";
    std::error_code ec;
    if (*file && std::filesystem::exists(file, ec)) {
        ImFontConfig config;
        config.MergeMode = true;
        ImFont* font = ImGui::GetIO().Fonts->AddFontFromFileTTF(file, 18.0f, &config);
        __android_log_print(ANDROID_LOG_INFO, "SotC-RT", "SOTC menu CJK font: %s face %d -> %s", file,
                            config.FontNo, font ? "ok" : "failed");
    } else {
        __android_log_print(ANDROID_LOG_INFO, "SotC-RT", "SOTC menu CJK font: %s not found", file);
    }
#endif
}

enum MenuTab { kTabDisplay, kTabPerf, kTabGrass, kTabSound, kTabControls, kTabGame, kTabDebug, kTabHelp, kTabCount };

struct MenuChoice {
    std::string label;
    std::string value;  // raw JSON for the launcher's settings, or an index for live ones
};

struct MenuItem {
    int tab = kTabDisplay;
    std::string label, help, hotkey;
    std::vector<MenuChoice> choices;
    std::function<int()> get;               // the current choice (-1: none of them)
    std::function<void(int)> set;           // pick a choice
    std::function<bool()> restart_pending;  // a change waits for the game to restart
    std::function<bool(int)> choice_ok;     // a choice this PC cannot take (skipped, grey)
    std::function<bool()> shown;            // rows that only matter with another setting
    std::function<bool()> enabled;
    bool restart = false;  // ◆: read when the game starts
    bool action = false;   // a button (one choice that runs something)
};

std::vector<MenuItem> items;
int items_lang = -1;
std::atomic<int> pending_fullscreen{-1};  // the menu's choice, for the window thread (UpdateTextInput)
int menu_tab = kTabDisplay;
std::array<int, kTabCount> menu_row{};
std::array<int, kTabCount> menu_first{};
bool menu_pad = false;            // the last menu input came from a controller
bool stick_x[2]{}, stick_y[2]{};  // the left stick's held directions (-, +)
enum MenuInput { kInUp, kInDown, kInLeft, kInRight, kInActivate, kInTabPrev, kInTabNext };
std::vector<int> menu_inputs;  // from HandleEvent, applied by DrawMenu (render thread)

int IndexOf(const std::vector<MenuChoice>& choices, const std::string& value) {
    for (size_t i = 0; i < choices.size(); ++i) {
        if (choices[i].value == value) {
            return int(i);
        }
    }
    return -1;
}

std::vector<MenuChoice> OnOff() {
    return {{L("Desligado", "Off"), "false"}, {L("Ligado", "On"), "true"}};
}

std::vector<MenuChoice> Quoted(std::initializer_list<std::pair<const char*, std::string>> list) {
    std::vector<MenuChoice> out;
    for (const auto& [value, label] : list) {
        out.push_back({label, "\"" + std::string(value) + "\""});
    }
    return out;
}

// A setting the game reads at start: saved in the launcher's settings, applied at the restart.
MenuItem& AddRestart(int tab, const char* key, const char* label, const char* help, std::vector<MenuChoice> choices,
                     const char* fallback) {
    MenuItem item;
    item.tab = tab;
    item.label = label;
    item.help = help;
    item.restart = true;
    item.choices = std::move(choices);
    const std::string k = key, fb = fallback;
    std::vector<std::string> values;
    for (const auto& c : item.choices) {
        values.push_back(c.value);
    }
    item.get = [k, fb, values] {
        std::string v = SettingRaw(k.c_str());
        for (size_t i = 0; i < values.size(); ++i) {
            if (values[i] == (v.empty() ? fb : v)) {
                return int(i);
            }
        }
        return -1;
    };
    item.set = [k, values](int i) { SaveLauncherSetting(k.c_str(), values[size_t(i)]); };
    item.restart_pending = [k, fb] {
        std::string now = SettingRaw(k.c_str()), start = StartRaw(k.c_str());
        return (now.empty() ? fb : now) != (start.empty() ? fb : start);
    };
    items.push_back(std::move(item));
    return items.back();
}

// A setting that applies at once.
MenuItem& AddLive(int tab, const char* label, const char* help, std::vector<MenuChoice> choices,
                  std::function<int()> get, std::function<void(int)> set) {
    MenuItem item;
    item.tab = tab;
    item.label = label;
    item.help = help;
    item.choices = std::move(choices);
    item.get = std::move(get);
    item.set = std::move(set);
    items.push_back(std::move(item));
    return items.back();
}

std::vector<MenuChoice> Indexed(std::initializer_list<const char*> labels) {
    std::vector<MenuChoice> out;
    for (const char* l : labels) {
        out.push_back({l, std::to_string(out.size())});
    }
    return out;
}

bool UpscalerAtStartIsTemporal() {
    const std::string v = Unquote(StartRaw("upscaler"));
    if (!v.empty()) {
        return v == "dlss" || v == "fsr4";
    }
    const char* env = std::getenv("SOTC_UPSCALER");
    return env && (std::strcmp(env, "dlss") == 0 || std::strcmp(env, "fsr4") == 0);
}

bool UpscalerIsTemporal() {
    const std::string v = LoadLauncherSetting("upscaler");
    return v.empty() ? UpscalerAtStartIsTemporal() : v == "dlss" || v == "fsr4";
}

void BuildItems() {
    items.clear();
    items_lang = MenuLanguage();
    auto& s = BbSettings::Get();

    // ---- Display
    AddLive(
        kTabDisplay, L("Tela cheia", "Fullscreen"),
        L("Alterna entre janela e tela cheia.", "Switches between a window and fullscreen."),
        {{L("Janela", "Window"), "0"}, {L("Tela cheia", "Fullscreen"), "1"}},
        [] {
            const int pending = pending_fullscreen.load(std::memory_order_relaxed);
            if (pending >= 0) {
                return pending;
            }
            return (g_window ? g_window->IsFullscreen() : BbSettings::Get().fullscreen.load()) ? 1 : 0;
        },
        [](int v) {
            BbSettings::Get().fullscreen = v != 0;
            dirty = true;
            // sotc: the window thread switches it (UpdateTextInput): SDL's switch waits for
            // that thread, which may be waiting for imgui_mutex held here (a hang, 16 Nov).
            pending_fullscreen.store(v, std::memory_order_relaxed);
            SaveLauncherSetting("fullscreen", v ? "true" : "false");
        })
        .hotkey = "F11";
    {
        std::vector<MenuChoice> outputs;
        for (const char* size : {"1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160", "1920x1200",
                                 "2560x1600", "2560x1080", "3440x1440", "3840x1600", "3840x1080", "5120x1440"}) {
            std::string label = size;
            label.replace(label.find('x'), 1, " × ");
            const std::string sz = size;
            const char* aspect = sz == "1920x1200" || sz == "2560x1600"                        ? "16:10"
                                 : sz == "2560x1080" || sz == "3440x1440" || sz == "3840x1600" ? "21:9"
                                 : sz == "3840x1080" || sz == "5120x1440"                      ? "32:9"
                                                                                               : "16:9";
            outputs.push_back({label + "  (" + aspect + ")", "\"" + sz + "\""});
        }
        AddRestart(kTabDisplay, "output_res", L("Resolução de saída", "Output resolution"),
                   L("O tamanho da imagem final. Com DLSS ou FSR 4 o jogo desenha menor e amplia até ela.",
                     "The size of the final picture. With DLSS or FSR 4 the game renders smaller and scales up to it."),
                   std::move(outputs), "\"1920x1080\"");
    }
    {
        MenuItem& up = AddRestart(kTabDisplay, "upscaler", L("Upscaler", "Upscaler"),
                                  L("Como a imagem do jogo é ampliada para a tela. FSR 1 e Bilinear trocam na hora; "
                                    "DLSS e FSR 4 valem ao reiniciar o jogo.",
                                    "How the game's picture is scaled to the screen. FSR 1 and Bilinear switch at "
                                    "once; DLSS and FSR 4 apply when the game restarts."),
                                  Quoted({{"fsr1", L("FSR 1 (AMD, qualquer placa)", "FSR 1 (AMD, any GPU)")},
                                          {"dlss", "NVIDIA DLSS"},
                                          {"fsr4", "AMD FSR 4.1"},
                                          {"bilinear", L("Bilinear (simples)", "Bilinear (plain)")}}),
                                  "\"fsr1\"");
        // FSR 1 <-> Bilinear apply at the next frame when the game did not start with DLSS / FSR 4.
        up.set = [](int i) {
            const char* keys[] = {"fsr1", "dlss", "fsr4", "bilinear"};
            if ((i == 0 || i == 3) && !UpscalerAtStartIsTemporal()) {
                SetUpscaler(i == 0 ? 0 : 1);
            } else {
                SaveLauncherSetting("upscaler", "\"" + std::string(keys[i]) + "\"");
            }
        };
        up.restart_pending = [] {
            const std::string now = LoadLauncherSetting("upscaler");
            return !now.empty() && (now == "dlss" || now == "fsr4" || UpscalerAtStartIsTemporal()) &&
                   now != Unquote(StartRaw("upscaler"));
        };
    }
    AddRestart(kTabDisplay, "dlss_mode", L("Modo do DLSS / FSR 4", "DLSS / FSR 4 mode"),
               L("Quanto menor a imagem desenhada, mais FPS e menos nitidez.",
                 "The smaller the rendered picture, the more FPS and the less sharpness."),
               Quoted({{"dlaa", L("DLAA (nativo)", "DLAA (native)")},
                       {"quality", L("Qualidade (1,5×)", "Quality (1.5×)")},
                       {"balanced", L("Equilibrado (1,72×)", "Balanced (1.72×)")},
                       {"performance", L("Desempenho (2×)", "Performance (2×)")},
                       {"ultra", L("Ultra Desempenho (3×)", "Ultra Performance (3×)")}}),
               "\"quality\"")
        .shown = UpscalerIsTemporal;
    {
        AddLive(
            kTabDisplay, L("Nitidez (RCAS)", "Sharpening (RCAS)"),
            L("O realce de nitidez do FSR 1. Vale na hora.", "FSR 1's sharpening. Applies at once."),
            Indexed(
                {L("Alta", "High"), L("Média (padrão)", "Medium (default)"), L("Baixa", "Low"), L("Desligada", "Off")}),
            [] { return RcasNow(); }, [](int i) { SetRcas(i); });
    }
    AddRestart(kTabDisplay, "dlss_sharpen", L("Nitidez do DLSS / FSR 4", "DLSS / FSR 4 sharpening"),
               L("O realce de nitidez depois do DLSS ou do FSR 4.", "The sharpening after DLSS or FSR 4."),
               Quoted({{"0", L("Alta (padrão)", "High (default)")},
                       {"0.5", L("Média", "Medium")},
                       {"1", L("Baixa", "Low")},
                       {"off", L("Desligada", "Off")}}),
               "\"0\"")
        .shown = UpscalerIsTemporal;
    MenuItem& neo_item = AddRestart(
        kTabDisplay, "neo", L("Modo PS4 Pro", "PS4 Pro mode"),
        L("Os gráficos do PS4 Pro: mais detalhe e sombras melhores. Em telas mais largas que 16:9 ele fica desligado.",
          "The PS4 Pro graphics: more detail and better shadows. On screens wider than 16:9 it stays off."),
        OnOff(), "false");
#ifdef __ANDROID__
    neo_item.shown = [] { return false; };  // sotc-android: only the plain PS4 mode on Android
#else
    (void)neo_item;
#endif
    AddRestart(kTabDisplay, "hdr", L("HDR do jogo", "Game HDR"),
               L("A renderização HDR do próprio jogo (pede um monitor HDR ligado no Windows).",
                 "The game's own HDR rendering (needs an HDR monitor turned on in Windows)."),
               OnOff(), "false");
    AddRestart(kTabDisplay, "af16", L("Filtro de texturas 16x", "16x texture filtering"),
               L("Texturas nítidas no chão visto de lado (filtro anisotrópico 16x).",
                 "Sharp textures on the ground seen at an angle (16x anisotropic filtering)."),
               OnOff(), "false");
    AddRestart(kTabDisplay, "present_mode", L("Sincronização (VSync)", "Sync (VSync)"),
               L("FIFO segue o monitor, sem cortes. Mailbox tem menos atraso. Immediate pode cortar a imagem.",
                 "FIFO follows the monitor, no tearing. Mailbox has less lag. Immediate may tear."),
               Quoted({{"Fifo", "FIFO (VSync)"}, {"Mailbox", "Mailbox"}, {"Immediate", "Immediate"}}), "\"Mailbox\"");
    const char* fx_help = L("Um efeito do motor do jogo, lido quando o jogo abre.",
                            "An effect of the game's engine, read when the game starts.");
    AddRestart(kTabDisplay, "fx_fog", L("Névoa atmosférica", "Atmospheric fog"), fx_help, OnOff(), "true");
    AddRestart(kTabDisplay, "fx_vignette", L("Vinheta (cantos escurecidos)", "Vignette (darkened corners)"), fx_help,
               OnOff(), "true");
    AddRestart(kTabDisplay, "fx_ssao", L("Oclusão ambiente (SSAO)", "Ambient occlusion (SSAO)"), fx_help, OnOff(),
               "true");
    AddRestart(kTabDisplay, "fx_motionblur", L("Borrão de movimento", "Motion blur"), fx_help, OnOff(), "true");

    // ---- Performance
    {
        MenuItem& fps = AddLive(
            kTabPerf, "FPS",
            L("O limite de quadros. Vale na hora; o modo 60 do próprio jogo (física certa) só entra ao reiniciar "
              "quando o jogo abriu em 30.",
              "The frame rate cap. Applies at once; the game's own 60 FPS mode (right physics) only comes in at a "
              "restart when the game started at 30."),
            Indexed({L("30 FPS (como no PS4)", "30 FPS (as on PS4)"), "60 FPS", L("Ilimitado", "Unlimited")}),
            [] { return FpsMode(); }, [](int i) { SetFpsMode(i); });
        fps.hotkey = "F7";
        fps.restart_pending = [] { return !SotcFpsCap::target_slot.load(std::memory_order_relaxed) && FpsMode() > 0; };
    }
    AddRestart(
        kTabPerf, "fps_dynamic", L("FPS dinâmico", "Dynamic FPS"),
        L("Em 60 FPS, quando o PC não segura 60 o jogo desce para um degrau estável (48 ou 40) em vez de oscilar.",
          "At 60 FPS, when the PC cannot hold 60 the game steps down to a steady rate (48 or 40) instead of swinging."),
        OnOff(), "true");
    AddLive(
        kTabPerf, L("Ritmo dos quadros", "Frame pacing"),
        L("Em 60 FPS e ilimitado: solta cada quadro no ritmo do jogo em vez de na grade do vblank.",
          "At 60 FPS and unlimited: releases each frame at the game's rate instead of on the vblank grid."),
        Indexed({L("Grade do vblank (original)", "Vblank grid (original)"),
                 L("Suave (ritmo do jogo)", "Smooth (game's rate)")}),
        [] { return SotcFpsCap::flip_pacer.load(std::memory_order_relaxed) ? 1 : 0; },
        [](int i) {
            if ((i == 1) != SotcFpsCap::flip_pacer.load(std::memory_order_relaxed)) {
                SotcFpsCap::TogglePacer();
            }
        })
        .hotkey = "F6";
    {
        MenuItem& fg = AddLive(
            kTabPerf, L("Geração de quadros", "Frame generation"),
            L("Cria quadros extras entre os do jogo. DLSS-G pede uma RTX 40 ou 50; FSR 3 roda em qualquer placa.",
              "Adds frames between the game's. DLSS-G needs an RTX 40 or 50; FSR 3 runs on any GPU."),
            Indexed({L("Desligada", "Off"), "NVIDIA DLSS-G", "AMD FSR 3"}),
            [] { return int(Vulkan::FrameGen::Current()); },
            [](int i) {
                const char* keys[] = {"\"off\"", "\"dlss\"", "\"fsr\""};
                if (Vulkan::FrameGen::Set(static_cast<Vulkan::FrameGen::Mode>(i))) {
                    SaveLauncherSetting("framegen", keys[i]);
                }
            });
        fg.hotkey = "F8";
        fg.choice_ok = [](int i) { return Vulkan::FrameGen::Available(static_cast<Vulkan::FrameGen::Mode>(i)); };
    }
    AddRestart(kTabPerf, "fg_mult", L("Multiplicador do DLSS-G", "DLSS-G multiplier"),
               L("Quantos quadros o DLSS-G cria. Acima de 2x só nas RTX 50.",
                 "How many frames DLSS-G makes. Above 2x on RTX 50 cards only."),
               Quoted({{"2", L("2x (padrão)", "2x (default)")},
                       {"3", "3x (RTX 50)"},
                       {"4", "4x (RTX 50)"},
                       {"6", "6x (RTX 50)"},
                       {"dynamic", L("Dinâmico", "Dynamic")}}),
               "\"2\"");
    AddRestart(kTabPerf, "fg_hudless", L("HUD firme na geração", "Steady HUD with frame generation"),
               L("O HUD e as letras não tremem com a geração de quadros.",
                 "The HUD and the letters do not shake with frame generation."),
               OnOff(), "false");
    {
        // sotc: "Maximum" in PS4 Pro mode exhausted the game's page pool until PR #288;
        // SOTC_MAX_IN_PRO=0 blocks it again.
        static const bool neo_blocks_max = [] {
            const char* v = std::getenv("SOTC_NEO");
            const char* allow = std::getenv("SOTC_MAX_IN_PRO");
            return v && v[0] == '1' && allow && allow[0] == '0';
        }();
        MenuItem& tex = AddLive(
            kTabPerf, L("Qualidade das texturas", "Texture quality"),
            L("Alta: folhas e pedras nítidas, estável. Máxima: sempre nítida, pede mais memória de vídeo. Desligada só "
              "aparece ao reiniciar.",
              "High: sharp leaves and rocks, stable. Maximum: always sharp, needs more video memory. Off only shows "
              "after a restart."),
            Indexed(
                {L("Desligada", "Off"), L("Alta (estável)", "High (stable)"), L("Máxima (nítida)", "Maximum (sharp)")}),
            [] { return TextureLevelNow(); }, [](int i) { SetTextureLevel(i); });
        tex.choice_ok = [](int i) { return !(neo_blocks_max && i == 2); };
        tex.restart_pending = [] {
            return LoadLauncherSetting("textures") == "off" && Unquote(StartRaw("textures")) != "off";
        };
    }
    {
        AddLive(
            kTabPerf, L("Reaproveitar sombras distantes", "Reuse far shadows"),
            L("Desenha as sombras distantes em quadros alternados: mais FPS, mas elas podem piscar.",
              "Draws far shadows on alternate frames: more FPS, but they may blink."),
            Indexed({L("Desligado", "Off"), L("Ligado", "On")}), [] { return ShadowReuseNow(); },
            [](int i) {
                SotcLive::shadow_reuse.store(i, std::memory_order_relaxed);
                SaveLauncherSetting("shadow_reuse", i ? "\"1\"" : "\"0\"");
            });
    }
    AddRestart(kTabPerf, "vram_use", L("Memória de vídeo", "Video memory"),
               L("Quanto da memória da placa o jogo usa antes de liberar texturas.",
                 "How much of the card's memory the game uses before it frees textures."),
               Quoted({{"low", L("Econômico (placas de 4–6 GB)", "Economy (4–6 GB cards)")},
                       {"normal", L("Padrão", "Default")},
                       {"high", L("Alto (placas de 8–12 GB)", "High (8–12 GB cards)")},
                       {"max", L("Máximo (placas de 16 GB ou mais)", "Maximum (16 GB cards or more)")}}),
               "\"normal\"");
    AddLive(
        kTabPerf, L("Painel de desempenho", "Performance overlay"),
        L("FPS, tempo de quadro e memória de vídeo no canto da tela.",
          "FPS, frame time and video memory in the corner of the screen."),
        Indexed({L("Escondido", "Hidden"), L("Mostrado", "Shown")}), [] { return OverlayOn() ? 1 : 0; },
        [](int i) {
            BbSettings::Get().show_fps = false;  // the ini setting only gives the initial state
            overlay_on.store(i != 0, std::memory_order_relaxed);
            SaveLauncherSetting("show_fps", i ? "true" : "false");
        })
        .hotkey = "F10";

    // ---- Grass: distance, height and detail are constants of the grass compute shaders (at once);
    // shadows and fade are engine settings read at start.
    {
        static const std::array<float, 5> env = [] {
            std::array<float, 5> g{1.f, 1.f, 1.f, 1.f, 1.f};
            if (const char* v = std::getenv("SOTC_GRASS")) {
                std::sscanf(v, "%f %f %f %f %f", &g[0], &g[1], &g[2], &g[3], &g[4]);
            }
            return g;
        }();
        const auto grass = [](const char* key, int slot, const char* label, const char* help,
                              std::vector<MenuChoice> choices) {
            std::vector<float> values;
            for (const auto& c : choices) {
                values.push_back(std::strtof(Unquote(c.value).c_str(), nullptr));
            }
            const std::string k = key;
            AddLive(
                kTabGrass, label, help, std::move(choices),
                [slot, values] {
                    const float v = SotcLive::grass[slot].load(std::memory_order_relaxed);
                    const float now = v >= 0.f ? v : env[size_t(slot)];
                    for (size_t i = 0; i < values.size(); ++i) {
                        if (values[i] == now) {
                            return int(i);
                        }
                    }
                    return -1;
                },
                [slot, values, k](int i) {
                    SotcLive::grass[slot].store(values[size_t(i)], std::memory_order_relaxed);
                    char text[16];
                    std::snprintf(text, sizeof(text), "\"%g\"", values[size_t(i)]);
                    SaveLauncherSetting(k.c_str(), text);
                });
        };
        const auto as_ps4 = L("Como no PS4", "As on PS4");
        const auto farther = [&](bool weeds) {
            auto c = Quoted({{"1", as_ps4},
                             {"2", L("2x mais longe", "2x farther")},
                             {"3", L("3x mais longe", "3x farther")},
                             {"5", L("5x mais longe", "5x farther")}});
            if (weeds) {
                c.push_back({L("10x mais longe (campo denso)", "10x farther (dense field)"), "\"10\""});
            }
            return c;
        };
        const auto heights = [&] {
            return Quoted({{"0.75", L("Mais baixa (75%)", "Lower (75%)")},
                           {"1", as_ps4},
                           {"1.5", L("Mais alta (150%)", "Taller (150%)")},
                           {"2", L("Bem mais alta (200%)", "Much taller (200%)")}});
        };
        grass("grass_detail", 4, L("Detalhe da grama", "Grass detail"),
              L("Lâminas completas mais longe: a grama e a sombra perto de você não surgem tarde.",
                "Full blades farther out: grass and its shadow near you no longer pop in late."),
              Quoted({{"1", as_ps4},
                      {"0.25", L("Alto", "High")},
                      {"0.15", L("Mais alto", "Higher")},
                      {"0.1", L("Muito alto", "Very high")}}));
        grass("grass_distance", 0, L("Distância da grama", "Grass distance"),
              L("Até onde a grama aparece. Mais longe pesa mais na placa.",
                "How far out the grass shows. Farther costs the GPU more."),
              farther(false));
        grass("grass_height", 1, L("Altura da grama", "Grass height"),
              L("Recomendado: como no PS4, ou 150% se gosta de mais grama; 200% vira arbusto.",
                "Recommended: as on PS4, or 150% if you like more grass; 200% turns it into bushes."),
              heights());
        grass("weed_distance", 2, L("Distância do mato", "Weed distance"),
              L("Até onde o mato aparece; 10x deixa o campo denso.",
                "How far out the weeds show; 10x makes a dense field."),
              farther(true));
        grass("weed_height", 3, L("Altura do mato", "Weed height"), L("A altura do mato.", "The height of the weeds."),
              heights());
        AddRestart(kTabGrass, "grass_shadows", L("Sombras da grama", "Grass shadows"),
                   L("Até onde a grama projeta sombra.", "How far out the grass casts shadows."),
                   Quoted({{"1", L("Perto (~3 m, mais leve)", "Near (~3 m, lighter)")},
                           {"2", L("Como no PS4 (~8 m)", "As on PS4 (~8 m)")},
                           {"3", L("Longe (~24 m, mais pesado)", "Far (~24 m, heavier)")}}),
                   "\"2\"");
        AddRestart(kTabGrass, "grass_fade", L("Esmaecimento da grama", "Grass fade"),
                   L("Abaixo de 1 a grama fica rala e a sombra dela também some; acima de 1, menos grama.",
                     "Below 1 the grass thins out and so does its shadow; above 1, less grass."),
                   Quoted({{"0.5", "0.5"}, {"0.75", "0.75"}, {"1", as_ps4}, {"2", "2"}, {"3", "3"}}), "\"1\"");
    }

    // ---- Sound
    if (runtime_audio_volume_percent && runtime_audio_set_volume_percent) {
        static const int volumes[] = {100, 150, 200, 300, 400, 500};
        std::vector<MenuChoice> choices;
        for (const int v : volumes) {
            choices.push_back(
                {std::to_string(v) + "%" + (v == 100 ? std::string("  ") + L("(original)", "(original)") : ""),
                 std::to_string(v)});
        }
        AddLive(
            kTabSound, L("Volume", "Volume"),
            L("O volume do jogo; 100% é o original.", "The game's volume; 100% is the original."), std::move(choices),
            [] {
                const int now = runtime_audio_volume_percent();
                for (int i = 0; i < 6; ++i) {
                    if (volumes[i] == now) {
                        return i;
                    }
                }
                return -1;
            },
            [](int i) {
                runtime_audio_set_volume_percent(volumes[i]);
                SaveLauncherSetting("volume", "\"" + std::to_string(volumes[i]) + "\"");
            });
    }
    AddRestart(kTabSound, "audio_channels", L("Canais de áudio", "Audio channels"),
               L("Automático deixa o Windows ajustar o 7.1 do jogo ao seu aparelho.",
                 "Automatic lets Windows fit the game's 7.1 to your device."),
               Quoted({{"auto", L("Automático (o do Windows)", "Automatic (Windows')")},
                       {"2", L("Estéreo 2.0", "Stereo 2.0")},
                       {"6", "Surround 5.1"},
                       {"8", "Surround 7.1"}}),
               "\"auto\"");
    AddRestart(kTabSound, "audio_lfe", L("Subwoofer (LFE)", "Subwoofer (LFE)"),
               L("Manda o canal de graves para o subwoofer.", "Sends the bass channel to the subwoofer."), OnOff(),
               "true");
    AddRestart(kTabSound, "sound_firmware", L("Módulos de som do console", "Console sound modules"),
               L("Usa os módulos de som do seu PS4 em vez do mixer embutido do port.",
                 "Uses your PS4's sound modules instead of the port's built-in mixer."),
               OnOff(), "false");

    // ---- Controls
    if (runtime_rumble_enabled && runtime_rumble_set) {
        AddLive(
            kTabControls, L("Vibração do controle", "Controller vibration"),
            L("Liga ou desliga a vibração do controle.", "Turns the controller's vibration on or off."),
            Indexed({L("Desligada", "Off"), L("Ligada", "On")}), [] { return runtime_rumble_enabled() ? 1 : 0; },
            [](int i) {
                runtime_rumble_set(i);
                SaveLauncherSetting("rumble", i ? "true" : "false");
            });
    }
    AddLive(
        kTabControls, L("Câmera pelo mouse", "Mouse camera"),
        L("Move a câmera com o mouse.", "Moves the camera with the mouse."),
        Indexed({L("Desligada", "Off"), L("Ligada", "On")}),
        [] { return BbSettings::Get().mouse_enabled.load() ? 1 : 0; },
        [](int i) {
            BbSettings::Get().mouse_enabled = i != 0;
            dirty = true;
            SaveLauncherSetting("mouse", i ? "true" : "false");
        });
    {
        static const float sens[] = {0.5f, 0.75f, 1.0f, 1.5f, 2.0f};
        static const char* keys[] = {"\"0.5\"", "\"0.75\"", "\"1.0\"", "\"1.5\"", "\"2.0\""};
        AddLive(
            kTabControls, L("Sensibilidade do mouse", "Mouse sensitivity"),
            L("A velocidade da câmera pelo mouse.", "How fast the mouse turns the camera."),
            Indexed({L("0,5 (lenta)", "0.5 (slow)"), L("0,75", "0.75"), L("1,0 (padrão)", "1.0 (default)"),
                     L("1,5", "1.5"), L("2,0 (rápida)", "2.0 (fast)")}),
            [] {
                const float now = BbSettings::Get().mouse_sens.load();
                int best = 0;
                for (int i = 1; i < 5; ++i) {
                    if (std::abs(sens[i] - now) < std::abs(sens[best] - now)) {
                        best = i;
                    }
                }
                return best;
            },
            [](int i) {
                BbSettings::Get().mouse_sens = sens[i];
                dirty = true;
                SaveLauncherSetting("mouse_sens", keys[i]);
            })
            .enabled = [] { return BbSettings::Get().mouse_enabled.load(); };
    }
    AddLive(
        kTabControls, L("Inverter eixo vertical (Y)", "Invert vertical axis (Y)"),
        L("Inverte a câmera pelo mouse para cima e para baixo.", "Inverts the mouse camera up and down."),
        Indexed({L("Desligado", "Off"), L("Ligado", "On")}),
        [] { return BbSettings::Get().mouse_invert.load() ? 1 : 0; },
        [](int i) {
            BbSettings::Get().mouse_invert = i != 0;
            dirty = true;
            SaveLauncherSetting("mouse_invert", i ? "true" : "false");
        })
        .enabled = [] { return BbSettings::Get().mouse_enabled.load(); };
    AddRestart(kTabControls, "button_icons", L("Ícones dos botões", "Button icons"),
               L("Os botões mostrados no jogo: os do PlayStation ou os do Xbox.",
                 "The buttons the game shows: PlayStation's or Xbox's."),
               Quoted({{"ps", L("PlayStation (do jogo)", "PlayStation (the game's)")}, {"xbox", "Xbox (A B X Y)"}}),
               "\"ps\"");

    // ---- Game
    AddLive(
        kTabGame, L("Idioma do menu", "Menu language"),
        L("O idioma deste menu. Os avisos do jogo (F7, F8) mudam ao reiniciar.",
          "This menu's language. The game's notices (F7, F8) change at the restart."),
        Indexed({"Português", "English", "Español", "简体中文", "한국어", "Русский"}), [] { return MenuLanguage(); },
        [](int i) {
            menu_lang.store(i, std::memory_order_relaxed);
            SaveLauncherSetting("ui_language", "\"" + std::string(kLangCodes[i]) + "\"");
        });
    AddRestart(kTabGame, "language", L("Idioma do jogo", "Game language"),
               L("O idioma dos textos e das legendas do jogo.", "The language of the game's texts and subtitles."),
               Quoted({{"", L("Automático (o do jogo)", "Automatic (the game's)")},
                       {"7", L("Português (Portugal)", "Portuguese (Portugal)")},
                       {"15", L("Português (Brasil)", "Portuguese (Brazil)")},
                       {"1", L("Inglês", "English")},
                       {"3", L("Espanhol", "Spanish")},
                       {"2", L("Francês", "French")},
                       {"4", L("Alemão", "German")},
                       {"5", L("Italiano", "Italian")},
                       {"0", L("Japonês", "Japanese")}}),
               "\"\"");
    // ---- Debug: the launcher's Debug page (test tools read at start) and the F5 / F9 actions.
    AddRestart(kTabDebug, "debug_menu", L("Menu de debug do jogo", "The game's debug menu"),
               L("O menu de testes da Bluepoint (F6 ou Start+Select no jogo): carregador de áreas, câmera livre, "
                 "estatísticas. O jogo pode ficar menos estável: desligue para jogar normalmente.",
                 "Bluepoint's test menu (F6 or Start+Select in game): area loader, free camera, statistics. The game "
                 "can be less stable: turn it off to play normally."),
               OnOff(), "false");
    AddRestart(kTabDebug, "skip_logos", L("Pular logos de abertura", "Skip opening logos"),
               L("Sem os logos e o aviso de salvamento ao abrir.", "No logos and autosave notice at start."), OnOff(),
               "false");
    AddRestart(kTabDebug, "skip_film", L("Pular filme e tela de título", "Skip intro film and title screen"),
               L("O jogo entra direto, sem o filme e a tela de título.",
                 "The game goes straight in, without the film and the title screen."),
               OnOff(), "false");
    AddRestart(kTabDebug, "debug_watch", L("Vigia da memória de texturas", "Texture memory watch"),
               L("Anota em user/events.log quando o jogo reaproveita memória de texturas ainda em uso. Útil para "
                 "relatar texturas com lixo colorido.",
                 "Writes to user/events.log when the game reuses memory of textures still in use. Useful when "
                 "reporting colour garbage on textures."),
               OnOff(), "false");
    AddRestart(kTabDebug, "dlss_compare", L("Comparar DLSS com FSR 1 (F9)", "Compare DLSS with FSR 1 (F9)"),
               L("Com DLSS ou FSR 4, a tecla F9 alterna entre ele e o FSR 1 para comparar a imagem.",
                 "With DLSS or FSR 4, the F9 key switches between it and FSR 1 to compare the picture."),
               OnOff(), "false");
    {
        MenuItem& cap = AddLive(
            kTabDebug, L("Capturar texturas", "Capture textures"),
            L("Salva as texturas do quadro atual em user/log/texcap_N.",
              "Saves the textures of the current frame to user/log/texcap_N."),
            {{L("Executar", "Run"), "0"}}, [] { return -1; },
            [](int) {
                SotcStats::tex_capture.store(true, std::memory_order_relaxed);
                toast_text = L("Texturas capturadas", "Textures captured");
                toast_until_ms.store(NowMs() + 2500, std::memory_order_relaxed);
            });
        cap.hotkey = "F5";
        cap.action = true;
        MenuItem& reload = AddLive(
            kTabDebug, L("Recarregar texturas", "Reload textures"),
            L("Envia de novo todas as texturas da memória do jogo para a placa (corrige texturas erradas na hora).",
              "Uploads every texture again from game memory to the GPU (fixes wrong textures on the spot)."),
            {{L("Executar", "Run"), "0"}}, [] { return -1; },
            [](int) {
                SotcStats::reload_all.store(true, std::memory_order_relaxed);
                toast_text = L("Texturas recarregadas", "Textures reloaded");
                toast_until_ms.store(NowMs() + 2500, std::memory_order_relaxed);
            });
        reload.hotkey = "F9";
        reload.action = true;
    }
    // ---- Help
    {
        MenuItem& help = AddLive(
            kTabHelp, L("Abrir GitHub do Porte", "Open Port GitHub"),
            L("Abre a página do projeto no GitHub para relatar issues, ver releases e acompanhar o desenvolvimento.",
              "Opens the project GitHub page to report issues, see releases and track development."),
            {{L("Abrir", "Open")}}, [] { return -1; },
            [](int) {
                #ifndef _WIN32
                toast_text = L("Copie o link: https://github.com/AjncSystem/ShadowOfTheColossus-Android",
                               "Copy link: https://github.com/AjncSystem/ShadowOfTheColossus-Android");
                toast_until_ms.store(NowMs() + 4000, std::memory_order_relaxed);
                #endif
            });
        help.action = true;
    }
    {
        MenuItem& changelog = AddLive(
            kTabHelp, L("Ver Changelog", "View Changelog"),
            L("Mostra o histórico de mudanças das versões recentes.",
              "Shows the changelog for recent versions."),
            {{L("Abrir", "Open")}}, [] { return -1; },
            [](int) {
                toast_text = L("Changelog: https://github.com/AjncSystem/ShadowOfTheColossus-Android/releases",
                               "Changelog: https://github.com/AjncSystem/ShadowOfTheColossus-Android/releases");
                toast_until_ms.store(NowMs() + 4000, std::memory_order_relaxed);
            });
        changelog.action = true;
    }
    {
        MenuItem& issue = AddLive(
            kTabHelp, L("Reportar Problema", "Report Issue"),
            L("Abre o template de issue de compatibilidade no GitHub para reportar bugs com seu dispositivo.",
              "Opens the compatibility issue template on GitHub to report bugs with your device."),
            {{L("Abrir", "Open")}}, [] { return -1; },
            [](int) {
                toast_text = L("Issues: https://github.com/AjncSystem/ShadowOfTheColossus-Android/issues/new/choose",
                               "Issues: https://github.com/AjncSystem/ShadowOfTheColossus-Android/issues/new/choose");
                toast_until_ms.store(NowMs() + 4000, std::memory_order_relaxed);
            });
        issue.action = true;
    }
    (void)s;
}

std::vector<int> TabRows(int tab) {
    std::vector<int> rows;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].tab == tab && (!items[i].shown || items[i].shown())) {
            rows.push_back(int(i));
        }
    }
    return rows;
}

bool ItemEnabled(const MenuItem& item) {
    return !item.enabled || item.enabled();
}

void PickChoice(MenuItem& item, int choice) {
    if (!ItemEnabled(item) || choice < 0 || choice >= int(item.choices.size()) ||
        (item.choice_ok && !item.choice_ok(choice)) || choice == item.get()) {
        return;
    }
    item.set(choice);
    SotcEvent::Log("MENU", "%s: %s", item.label.c_str(), item.choices[size_t(choice)].label.c_str());
}

void StepItem(MenuItem& item, int direction) {
    const int n = int(item.choices.size());
    if (n == 0 || !ItemEnabled(item)) {
        return;
    }
    if (item.action) {  // a button: any change runs it
        item.set(0);
        SotcEvent::Log("MENU", "%s", item.label.c_str());
        return;
    }
    int at = std::max(item.get(), direction > 0 ? -1 : 0);
    for (int tries = 0; tries < n; ++tries) {
        at = (at + direction + n) % n;
        if (!item.choice_ok || item.choice_ok(at)) {
            PickChoice(item, at);
            return;
        }
    }
}

void ApplyMenuInput(int input) {
    if (input == kInTabPrev || input == kInTabNext) {
        menu_tab = (menu_tab + (input == kInTabNext ? 1 : kTabCount - 1)) % kTabCount;
        return;
    }
    const auto rows = TabRows(menu_tab);
    if (rows.empty()) {
        return;
    }
    int& row = menu_row[size_t(menu_tab)];
    row = std::clamp(row, 0, int(rows.size()) - 1);
    const int n = int(rows.size());
    switch (input) {
        case kInUp:
            row = (row + n - 1) % n;
            break;
        case kInDown:
            row = (row + 1) % n;
            break;
        case kInLeft:
            StepItem(items[size_t(rows[size_t(row)])], -1);
            break;
        case kInRight:
        case kInActivate:
            StepItem(items[size_t(rows[size_t(row)])], +1);
            break;
        default:
            break;
    }
}

// The game's palette: weathered stone, cloudy sky, sand and aged gold.
namespace Pal {
constexpr ImU32 SkyTop = IM_COL32(58, 66, 76, 236);
constexpr ImU32 SkyLow = IM_COL32(16, 18, 22, 246);
constexpr ImU32 Haze = IM_COL32(120, 130, 140, 34);
constexpr ImU32 StoneHi = IM_COL32(62, 66, 70, 245);
constexpr ImU32 StoneLo = IM_COL32(40, 43, 47, 245);
constexpr ImU32 Panel = IM_COL32(24, 27, 31, 220);
constexpr ImU32 PanelSel = IM_COL32(48, 50, 51, 238);
constexpr ImU32 ValueBox = IM_COL32(15, 17, 20, 232);
constexpr ImU32 Gold = IM_COL32(200, 164, 98, 255);
constexpr ImU32 GoldBright = IM_COL32(238, 210, 148, 255);
constexpr ImU32 GoldDeep = IM_COL32(150, 122, 74, 255);
constexpr ImU32 GoldFill = IM_COL32(190, 155, 94, 255);
constexpr ImU32 Ink = IM_COL32(28, 24, 18, 255);
constexpr ImU32 Sand = IM_COL32(214, 204, 184, 255);
constexpr ImU32 SandDim = IM_COL32(150, 142, 126, 255);
constexpr ImU32 Grey = IM_COL32(100, 100, 100, 255);
constexpr ImU32 Amber = IM_COL32(218, 150, 72, 255);
constexpr ImU32 AmberBand = IM_COL32(84, 56, 24, 238);
constexpr ImU32 Moss = IM_COL32(150, 176, 132, 255);
constexpr ImU32 Cap = IM_COL32(206, 194, 168, 255);
}  // namespace Pal

ImVec2 MeasureText(float px, const char* text, float wrap = 0.0f) {
    return ImGui::GetFont()->CalcTextSizeA(px, FLT_MAX, wrap, text);
}

void PutText(ImDrawList* d, float px, ImVec2 at, ImU32 color, const char* text, float wrap = 0.0f) {
    d->AddText(ImGui::GetFont(), px, at, color, text, nullptr, wrap);
}

// A text cut to a width, with "…".
std::string Fit(float px, const std::string& text, float width) {
    if (MeasureText(px, text.c_str()).x <= width) {
        return text;
    }
    std::string out = text;
    while (!out.empty() && MeasureText(px, (out + "…").c_str()).x > width) {
        out.pop_back();
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) {
            out.pop_back();  // whole UTF-8 characters
        }
        if (!out.empty() && static_cast<unsigned char>(out.back()) >= 0xC0) {
            out.pop_back();
        }
    }
    return out + "…";
}

void DrawMenu() {
    if (items_lang != MenuLanguage()) {
        BuildItems();
    }
    for (const int input : menu_inputs) {
        ApplyMenuInput(input);
        if (items_lang != MenuLanguage()) {
            BuildItems();  // the language changed: the texts are built again
        }
    }
    menu_inputs.clear();

    ImGuiIO& io = ImGui::GetIO();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->WorkPos;
    const float W = vp->WorkSize.x, H = vp->WorkSize.y;
    const float u = std::max(0.5f, std::min(W / 1920.0f, H / 1080.0f));
    ImGui::SetNextWindowPos(o);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##sotc_menu", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const ImVec2 mouse = io.MousePos;
    const auto inside = [&](ImVec2 a, ImVec2 b) {
        return mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y;
    };
    const auto clicked = [&](ImVec2 a, ImVec2 b) { return click && inside(a, b); };
    bool close = false;

    // Backdrop: a cloudy sky fading into the dark, the game faint behind it.
    d->AddRectFilledMultiColor(o, ImVec2(o.x + W, o.y + H), Pal::SkyTop, Pal::SkyTop, Pal::SkyLow, Pal::SkyLow);
    d->AddRectFilledMultiColor(o, ImVec2(o.x + W, o.y + H * 0.30f), Pal::Haze, Pal::Haze, IM_COL32(0, 0, 0, 0),
                               IM_COL32(0, 0, 0, 0));

    // The content column: at most 1720 units wide, centred (21:9 and 32:9 screens).
    const float cw = std::min(W - 80.0f * u, 1720.0f * u);
    const float x0 = o.x + (W - cw) * 0.5f, x1 = x0 + cw;

    // Header: the title, the port's version and the PC's numbers.
    {
        const float ty = o.y + 30.0f * u;
        PutText(d, 30.0f * u, ImVec2(x0, ty), Pal::GoldBright, "SHADOW OF THE COLOSSUS");
        static const std::string version = [] {
            const char* v = std::getenv("SOTC_PORT_VERSION");
            return v ? std::string("  ·  PC ") + v : std::string();
        }();
        const std::string sub = std::string(L("Configurações", "Settings")) + version;
        PutText(d, 17.0f * u, ImVec2(x0 + 2.0f * u, ty + 38.0f * u), Pal::SandDim, sub.c_str());
        char info[192];
        int len = std::snprintf(info, sizeof(info), "%.0f FPS  ·  %.1f ms",
                                frame_ms_avg > 0.0f ? 1000.0f / frame_ms_avg : 0.0f, frame_ms_avg);
        if (s_instance && len > 0 && len < int(sizeof(info))) {
            std::snprintf(info + len, sizeof(info) - size_t(len), "  ·  %s  ·  %llu / %llu MB",
                          std::string(s_instance->GetModelName()).c_str(),
                          static_cast<unsigned long long>(s_instance->GetDeviceMemoryUsage() >> 20),
                          static_cast<unsigned long long>(s_instance->GetTotalMemoryBudget() >> 20));
        }
        const ImVec2 isz = MeasureText(16.0f * u, info);
        PutText(d, 16.0f * u, ImVec2(x1 - isz.x, ty + 40.0f * u), Pal::SandDim, info);
    }

    // Tab bar on a band of stone, between the Q / E (L1 / R1) keys.
    static const std::string button_icons = Unquote(SettingRaw("button_icons"));
    const bool xbox = button_icons == "xbox";
    const float bar_y = o.y + 112.0f * u, bar_h = 54.0f * u;
    d->AddRectFilledMultiColor(ImVec2(o.x, bar_y), ImVec2(o.x + W, bar_y + bar_h), Pal::StoneHi, Pal::StoneHi,
                               Pal::StoneLo, Pal::StoneLo);
    d->AddLine(ImVec2(o.x, bar_y), ImVec2(o.x + W, bar_y), IM_COL32(90, 92, 94, 200), 1.0f * u);
    d->AddLine(ImVec2(o.x, bar_y + bar_h), ImVec2(o.x + W, bar_y + bar_h), Pal::GoldDeep, 1.5f * u);
    const auto key_cap = [&](float x, float y, const char* key, float h) {
        const float px = h * 0.62f;
        const ImVec2 ts = MeasureText(px, key);
        const float w = std::max(h, ts.x + h * 0.5f);
        d->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), Pal::Cap, 4.0f * u);
        PutText(d, px, ImVec2(x + (w - ts.x) * 0.5f, y + (h - ts.y) * 0.5f), Pal::Ink, key);
        return w;
    };
    {
        const char* tab_names[kTabCount] = {L("Imagem", "Display"),
                                            L("Desempenho", "Performance"),
                                            L("Grama", "Grass"),
                                            L("Som", "Sound"),
                                            L("Controles", "Controls"),
                                            L("Jogo", "Game"),
                                            "Debug",
                                            L("Ajuda", "Help")};
        const float cap_h = 28.0f * u;
        const char* prev_key = menu_pad ? (xbox ? "LB" : "L1") : "Q";
        const char* next_key = menu_pad ? (xbox ? "RB" : "R1") : "E";
        const float tab_px = 21.0f * u, pad = 30.0f * u;
        float total = 0.0f;
        for (const char* name : tab_names) {
            total += MeasureText(tab_px, name).x + pad * 2.0f;
        }
        float x = x0 + (cw - total) * 0.5f;
        const float cap_y = bar_y + (bar_h - cap_h) * 0.5f;
        const float pw = key_cap(x - 54.0f * u, cap_y, prev_key, cap_h);
        if (clicked(ImVec2(x - 54.0f * u, cap_y), ImVec2(x - 54.0f * u + pw, cap_y + cap_h))) {
            ApplyMenuInput(kInTabPrev);
        }
        for (int i = 0; i < kTabCount; ++i) {
            const ImVec2 ts = MeasureText(tab_px, tab_names[i]);
            const float w = ts.x + pad * 2.0f;
            const ImVec2 a(x, bar_y), b(x + w, bar_y + bar_h);
            const bool on = i == menu_tab;
            if (on) {
                d->AddRectFilledMultiColor(a, b, IM_COL32(84, 80, 70, 250), IM_COL32(84, 80, 70, 250),
                                           IM_COL32(60, 57, 50, 250), IM_COL32(60, 57, 50, 250));
                d->AddRectFilled(ImVec2(a.x, b.y - 3.0f * u), b, Pal::Gold);
            } else if (inside(a, b)) {
                d->AddRectFilled(a, b, IM_COL32(255, 255, 255, 14));
            }
            PutText(d, tab_px, ImVec2(x + pad, bar_y + (bar_h - ts.y) * 0.5f), on ? Pal::GoldBright : Pal::SandDim,
                    tab_names[i]);
            if (clicked(a, b)) {
                menu_tab = i;
            }
            x += w;
        }
        const float nw = key_cap(x + 26.0f * u, cap_y, next_key, cap_h);
        if (clicked(ImVec2(x + 26.0f * u, cap_y), ImVec2(x + 26.0f * u + nw, cap_y + cap_h))) {
            ApplyMenuInput(kInTabNext);
        }
    }

    // Restart band and footer heights.
    std::vector<std::string> waiting;
    for (const MenuItem& item : items) {
        if (item.restart_pending && item.restart_pending()) {
            waiting.push_back(item.label);
        }
    }
    const float footer_h = 64.0f * u;
    const float band_h = waiting.empty() ? 0.0f : 46.0f * u;
    const float area_top = bar_y + bar_h + 26.0f * u;
    const float area_bottom = o.y + H - footer_h - band_h - (band_h > 0 ? 16.0f * u : 0.0f) - 10.0f * u;

    // Rows of the tab.
    const auto rows = TabRows(menu_tab);
    int& row = menu_row[size_t(menu_tab)];
    row = rows.empty() ? 0 : std::clamp(row, 0, int(rows.size()) - 1);
    const float list_w = cw * 0.63f;
    const float label_w = list_w * 0.52f, value_w = list_w - label_w - 10.0f * u;
    const float row_h = 48.0f * u, gap = 6.0f * u;
    const int fit = std::max(1, int((area_bottom - area_top + gap) / (row_h + gap)));
    int& first = menu_first[size_t(menu_tab)];
    if (row < first) {
        first = row;
    } else if (row >= first + fit) {
        first = row - fit + 1;
    }
    first = std::clamp(first, 0, std::max(0, int(rows.size()) - fit));
    if (io.MouseWheel != 0.0f && inside(ImVec2(x0, area_top), ImVec2(x0 + list_w, area_bottom))) {
        first = std::clamp(first - int(io.MouseWheel), 0, std::max(0, int(rows.size()) - fit));
        row = std::clamp(row, first, first + fit - 1);
    }
    float y = area_top;
    const float label_px = 20.0f * u, value_px = 18.5f * u;
    for (int n = first; n < int(rows.size()) && n < first + fit; ++n) {
        MenuItem& item = items[size_t(rows[size_t(n)])];
        const bool on = n == row;
        const bool enabled = ItemEnabled(item);
        const ImVec2 ra(x0, y), rb(x0 + label_w, y + row_h);
        d->AddRectFilled(ra, rb, on ? Pal::PanelSel : Pal::Panel, 3.0f * u);
        if (on) {
            d->AddRectFilled(ra, ImVec2(ra.x + 4.0f * u, rb.y), Pal::Gold, 2.0f * u);
        }
        if (clicked(ra, rb)) {
            row = n;
        }
        // Label, its key and the ◆ of a setting read at start.
        const ImU32 label_col = !enabled ? Pal::Grey : on ? Pal::GoldBright : Pal::Sand;
        float lx = ra.x + 20.0f * u;
        const float marks_w = (item.hotkey.empty() ? 0.0f : 52.0f * u) + (item.restart ? 24.0f * u : 0.0f);
        const std::string label = Fit(label_px, item.label, label_w - 28.0f * u - marks_w);
        const ImVec2 ls = MeasureText(label_px, label.c_str());
        PutText(d, label_px, ImVec2(lx, y + (row_h - ls.y) * 0.5f), label_col, label.c_str());
        lx += ls.x + 10.0f * u;
        if (item.restart) {
            const ImVec2 ds = MeasureText(13.0f * u, "◆");
            PutText(d, 13.0f * u, ImVec2(lx, y + (row_h - ds.y) * 0.5f), Pal::Amber, "◆");
            lx += ds.x + 10.0f * u;
        }
        if (!item.hotkey.empty()) {
            const ImVec2 hs = MeasureText(14.0f * u, item.hotkey.c_str());
            PutText(d, 14.0f * u, ImVec2(lx, y + (row_h - hs.y) * 0.5f), Pal::SandDim, item.hotkey.c_str());
        }

        // The value: two choices side by side, more between ◀ ▶.
        const float vx = x0 + label_w + 10.0f * u;
        const int now = item.get();
        if (item.choices.size() == 2) {
            const float half = value_w * 0.5f;
            for (int c = 0; c < 2; ++c) {
                const bool lit = c == now;
                const bool ok = !item.choice_ok || item.choice_ok(c);
                const ImVec2 a(vx + half * float(c) + (c ? 2.0f * u : 0.0f), y),
                    b(vx + half * float(c + 1) - (c ? 0.0f : 2.0f * u), y + row_h);
                const ImU32 fill = lit ? (on && enabled ? Pal::GoldFill : IM_COL32(86, 72, 48, 240)) : Pal::ValueBox;
                d->AddRectFilled(a, b, fill, 3.0f * u);
                const ImU32 ink = !enabled || !ok ? Pal::Grey : lit ? (on ? Pal::Ink : Pal::GoldBright) : Pal::SandDim;
                const std::string text = Fit(value_px, item.choices[size_t(c)].label, half - 16.0f * u);
                const ImVec2 ts = MeasureText(value_px, text.c_str());
                PutText(d, value_px, ImVec2(a.x + (b.x - a.x - ts.x) * 0.5f, y + (row_h - ts.y) * 0.5f), ink,
                        text.c_str());
                if (clicked(a, b)) {
                    row = n;
                    PickChoice(item, c);
                }
            }
            if (on) {
                d->AddRect(ImVec2(vx - 2.0f * u, y - 2.0f * u), ImVec2(vx + value_w + 2.0f * u, y + row_h + 2.0f * u),
                           Pal::GoldBright, 4.0f * u, 0, 1.5f * u);
            }
        } else {
            const ImVec2 a(vx, y), b(vx + value_w, y + row_h);
            d->AddRectFilled(a, b, on && enabled ? Pal::GoldFill : Pal::ValueBox, 3.0f * u);
            if (on) {
                d->AddRect(ImVec2(a.x - 2.0f * u, a.y - 2.0f * u), ImVec2(b.x + 2.0f * u, b.y + 2.0f * u),
                           Pal::GoldBright, 4.0f * u, 0, 1.5f * u);
            }
            const ImU32 ink = !enabled ? Pal::Grey : on ? Pal::Ink : Pal::Sand;
            const ImU32 arrow = !enabled ? Pal::Grey : on ? Pal::Ink : Pal::GoldDeep;
            const std::string value = item.action ? item.choices[0].label + "  ↵"
                                      : now >= 0  ? item.choices[size_t(now)].label
                                                  : std::string("—");
            if (item.action && !on) {
                d->AddRect(a, b, Pal::GoldDeep, 3.0f * u, 0, 1.0f * u);  // a button
            }
            const std::string text = Fit(value_px, value, value_w - 80.0f * u);
            const ImVec2 ts = MeasureText(value_px, text.c_str());
            PutText(d, value_px, ImVec2(a.x + (value_w - ts.x) * 0.5f, y + (row_h - ts.y) * 0.5f), ink, text.c_str());
            const float apx = 14.0f * u;
            const ImVec2 as = MeasureText(apx, "◀");
            if (!item.action) {
                PutText(d, apx, ImVec2(a.x + 14.0f * u, y + (row_h - as.y) * 0.5f), arrow, "◀");
                PutText(d, apx, ImVec2(b.x - 14.0f * u - as.x, y + (row_h - as.y) * 0.5f), arrow, "▶");
            }
            if (clicked(a, ImVec2(a.x + value_w * 0.5f, b.y))) {
                row = n;
                StepItem(item, -1);
            } else if (clicked(ImVec2(a.x + value_w * 0.5f, a.y), b)) {
                row = n;
                StepItem(item, +1);
            }
        }
        y += row_h + gap;
    }
    // More rows above or below.
    if (first > 0) {
        PutText(d, 14.0f * u, ImVec2(x0 + label_w * 0.5f, area_top - 20.0f * u), Pal::SandDim, "▲");
    }
    if (first + fit < int(rows.size())) {
        PutText(d, 14.0f * u, ImVec2(x0 + label_w * 0.5f, y - 2.0f * u), Pal::SandDim, "▼");
    }

    // Help for the chosen row, on the right.
    if (!rows.empty()) {
        const MenuItem& item = items[size_t(rows[size_t(row)])];
        const float hx = x0 + list_w + 40.0f * u, hw = x1 - hx;
        const float pad = 22.0f * u;
        const float title_px = 23.0f * u, body_px = 18.0f * u, note_px = 16.5f * u;
        const float wrap = hw - pad * 2.0f;
        const ImVec2 title = MeasureText(title_px, item.label.c_str(), wrap);
        const ImVec2 body = MeasureText(body_px, item.help.c_str(), wrap);
        const char* note = item.restart ? L("◆  Vale ao reiniciar o jogo", "◆  Applies when the game restarts")
                                        : L("●  Vale na hora", "●  Applies at once");
        const ImVec2 ns = MeasureText(note_px, note, wrap);
        const float hh = pad + title.y + 14.0f * u + body.y + 24.0f * u + ns.y + pad;
        const ImVec2 a(hx, area_top), b(x1, area_top + hh);
        d->AddRectFilled(a, b, Pal::Panel, 4.0f * u);
        d->AddRect(a, b, IM_COL32(110, 100, 80, 120), 4.0f * u, 0, 1.0f * u);
        d->AddRectFilled(a, ImVec2(b.x, a.y + 3.0f * u), Pal::GoldDeep, 4.0f * u, ImDrawFlags_RoundCornersTop);
        float hy = a.y + pad;
        PutText(d, title_px, ImVec2(hx + pad, hy), Pal::GoldBright, item.label.c_str(), wrap);
        hy += title.y + 14.0f * u;
        PutText(d, body_px, ImVec2(hx + pad, hy), Pal::Sand, item.help.c_str(), wrap);
        hy += body.y + 12.0f * u;
        d->AddLine(ImVec2(hx + pad, hy), ImVec2(b.x - pad, hy), IM_COL32(110, 100, 80, 120), 1.0f * u);
        hy += 12.0f * u;
        PutText(d, note_px, ImVec2(hx + pad, hy), item.restart ? Pal::Amber : Pal::Moss, note, wrap);
    }

    // The restart band: what waits for the game to start again (kept in the launcher's settings).
    if (!waiting.empty()) {
        const float by = o.y + H - footer_h - band_h - 16.0f * u;
        const ImVec2 a(x0, by), b(x1, by + band_h);
        d->AddRectFilled(a, b, Pal::AmberBand, 4.0f * u);
        d->AddRect(a, b, Pal::Amber, 4.0f * u, 0, 1.5f * u);
        std::string list;
        for (const auto& w : waiting) {
            list += (list.empty() ? "" : ", ") + w;
        }
        const std::string head =
            std::string("⚠  ") + L("Reinicie o jogo para aplicar", "Restart the game to apply") + ":  ";
        const float px = 18.5f * u;
        const ImVec2 hs = MeasureText(px, head.c_str());
        PutText(d, px, ImVec2(a.x + 18.0f * u, by + (band_h - hs.y) * 0.5f), Pal::GoldBright, head.c_str());
        const std::string rest = Fit(px, list, cw - hs.x - 36.0f * u);
        PutText(d, px, ImVec2(a.x + 18.0f * u + hs.x, by + (band_h - hs.y) * 0.5f), Pal::Sand, rest.c_str());
    }

    // Footer: "kept automatically" on the left, the keys on the right (keyboard or controller,
    // whichever was used last).
    {
        const float fy = o.y + H - footer_h + (footer_h - 30.0f * u) * 0.5f;
        d->AddLine(ImVec2(x0, o.y + H - footer_h), ImVec2(x1, o.y + H - footer_h), IM_COL32(110, 100, 80, 90),
                   1.0f * u);
        PutText(d, 16.0f * u, ImVec2(x0, fy + 5.0f * u), Pal::SandDim,
                L("Tudo fica salvo automaticamente", "Everything is saved automatically"));
        const float cap_h = 28.0f * u;
        float kx = x1;
        const auto group = [&](const char* label, std::initializer_list<const char*> keys, bool closes) {
            const float right = kx;
            const ImVec2 ls = MeasureText(17.0f * u, label);
            kx -= ls.x;
            PutText(d, 17.0f * u, ImVec2(kx, fy + (cap_h - ls.y) * 0.5f), Pal::Sand, label);
            kx -= 10.0f * u;
            for (auto it = std::rbegin(keys); it != std::rend(keys); ++it) {
                const float w = std::max(cap_h, MeasureText(cap_h * 0.62f, *it).x + cap_h * 0.5f);
                kx -= w;
                key_cap(kx, fy, *it, cap_h);
                kx -= 5.0f * u;
            }
            if (closes && clicked(ImVec2(kx, fy), ImVec2(right, fy + cap_h))) {
                close = true;
            }
            kx -= 30.0f * u;
        };
        if (menu_pad) {
            group(L("Fechar", "Close"), {xbox ? "B" : "○"}, true);
            group(L("Abas", "Tabs"), {xbox ? "LB" : "L1", xbox ? "RB" : "R1"}, false);
            group(L("Mudar", "Change"), {"◀", "▶"}, false);
            group(L("Escolher", "Choose"), {"▲", "▼"}, false);
        } else {
            group(L("Fechar", "Close"), {"Esc"}, true);
            group(L("Abas", "Tabs"), {"Q", "E"}, false);
            group(L("Mudar", "Change"), {"◀", "▶"}, false);
            group(L("Escolher", "Choose"), {"▲", "▼"}, false);
        }
    }
    ImGui::End();
    if (close) {
        SetOpen(false);
    }
}

// Menu input from the window thread (under imgui_mutex): keys, buttons and the left stick become
// menu moves, applied at the next frame. Returns true when the event was the menu's.
bool MenuEvent(const SDL_Event& event) {
    switch (event.type) {
        case SDL_EVENT_KEY_DOWN: {
            menu_pad = false;
            const bool repeat = event.key.repeat;
            switch (event.key.key) {
                case SDLK_UP:
                case SDLK_W:
                    menu_inputs.push_back(kInUp);
                    break;
                case SDLK_DOWN:
                case SDLK_S:
                    menu_inputs.push_back(kInDown);
                    break;
                case SDLK_LEFT:
                case SDLK_A:
                    menu_inputs.push_back(kInLeft);
                    break;
                case SDLK_RIGHT:
                case SDLK_D:
                    menu_inputs.push_back(kInRight);
                    break;
                case SDLK_RETURN:
                case SDLK_KP_ENTER:
                case SDLK_SPACE:
                    if (!repeat) {
                        menu_inputs.push_back(kInActivate);
                    }
                    break;
                case SDLK_Q:
                case SDLK_PAGEUP:
                    if (!repeat) {
                        menu_inputs.push_back(kInTabPrev);
                    }
                    break;
                case SDLK_E:
                case SDLK_PAGEDOWN:
                    if (!repeat) {
                        menu_inputs.push_back(kInTabNext);
                    }
                    break;
                case SDLK_TAB:
                    if (!repeat) {
                        menu_inputs.push_back((event.key.mod & SDL_KMOD_SHIFT) ? kInTabPrev : kInTabNext);
                    }
                    break;
                default:
                    break;
            }
            return true;
        }
        case SDL_EVENT_KEY_UP:
        case SDL_EVENT_TEXT_INPUT:
            return true;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            menu_pad = true;
            switch (event.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP:
                    menu_inputs.push_back(kInUp);
                    break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
                    menu_inputs.push_back(kInDown);
                    break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
                    menu_inputs.push_back(kInLeft);
                    break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
                    menu_inputs.push_back(kInRight);
                    break;
                case SDL_GAMEPAD_BUTTON_SOUTH:
                    menu_inputs.push_back(kInActivate);
                    break;
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
                    menu_inputs.push_back(kInTabPrev);
                    break;
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
                    menu_inputs.push_back(kInTabNext);
                    break;
                case SDL_GAMEPAD_BUTTON_EAST:
                case SDL_GAMEPAD_BUTTON_START:
                    SetOpen(false);
                    break;
                default:
                    break;
            }
            return true;
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            return true;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
            const bool lx = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX;
            const bool ly = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY;
            if (!lx && !ly) {
                return true;
            }
            bool* held = lx ? stick_x : stick_y;
            const bool neg = event.gaxis.value < -20000, pos = event.gaxis.value > 20000;
            if (neg && !held[0]) {
                menu_pad = true;
                menu_inputs.push_back(lx ? kInLeft : kInUp);
            }
            if (pos && !held[1]) {
                menu_pad = true;
                menu_inputs.push_back(lx ? kInRight : kInDown);
            }
            held[0] = neg;
            held[1] = pos;
            return true;
        }
        default:
            return false;
    }
}

// The game's text dialog: what is typed, and how to finish (keyboard or controller).
void TextEntryBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.42f),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(viewport->WorkSize.x * 0.32f, 0.0f),
                                        ImVec2(viewport->WorkSize.x * 0.8f, FLT_MAX));
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::Begin("##text_entry", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextColored(ImVec4(0.85f, 0.72f, 0.45f, 1.0f), "%s", text_entry_prompt.c_str());
    ImGui::Separator();
    ImGui::SetWindowFontScale(1.4f);
    ImGui::Text("%s_", text_entry_text.c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Separator();
    ImGui::TextDisabled("Keyboard: type, Backspace to erase, Enter = OK, Esc = cancel");
    ImGui::TextDisabled("Controller: Cross (A) = OK, Circle (B) = cancel");
    ImGui::End();
}

// The game's save/load slot list: one entry per save, the selected one highlighted.
void SaveListBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.46f, viewport->WorkSize.y * 0.62f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.94f);
    ImGui::Begin("##save_list", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings);
    ImGui::SetWindowFontScale(1.25f);
    ImGui::PushTextWrapPos(0.0f);  // sotc: save dialog messages are whole sentences
    ImGui::TextColored(ImVec4(0.85f, 0.72f, 0.45f, 1.0f), "%s", list_title.c_str());
    ImGui::PopTextWrapPos();
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Separator();
    const float footer = ImGui::GetTextLineHeightWithSpacing() * 2.2f;
    ImGui::BeginChild("##items", ImVec2(0.0f, -footer));
    // sotc: rows with the save's picture on the left (16:9 of 228x128) and its text on the right.
    const bool any_icon =
        std::any_of(list_icons.begin(), list_icons.end(), [](const std::string& p) { return !p.empty(); });
    const float row_h = any_icon ? ImGui::GetTextLineHeightWithSpacing() * 4.2f : 0.0f;
    for (int i = 0; i < static_cast<int>(list_items.size()); ++i) {
        ImGui::PushID(i);
        const bool selected = i == list_selected;
        ImTextureData* icon = i < static_cast<int>(list_icons.size()) ? IconTexture(list_icons[i]) : nullptr;
        const ImVec2 start = ImGui::GetCursorPos();
        const bool clicked =
            any_icon ? ImGui::Selectable("##row", selected,
                                         ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap,
                                         ImVec2(0.0f, row_h))
                     : ImGui::Selectable(list_items[i].c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick);
        if (clicked) {
            list_selected = i;
            if (ImGui::IsMouseDoubleClicked(0)) {
                list_result = i;
            }
        }
        if (any_icon) {
            const ImVec2 end = ImGui::GetCursorPos();
            const float pad = row_h * 0.06f;
            const float img_h = row_h - pad * 2.0f;
            const float img_w =
                icon ? img_h * float(icon->Width) / float(std::max(icon->Height, 1)) : img_h * 228.0f / 128.0f;
            ImGui::SetCursorPos(ImVec2(start.x + pad, start.y + pad));
            if (icon) {
                ImGui::Image(icon->GetTexRef(), ImVec2(img_w, img_h));
            } else {
                ImGui::Dummy(ImVec2(img_w, img_h));
            }
            const float text_x = start.x + pad * 3.0f + img_w;
            const float text_h = ImGui::CalcTextSize(list_items[i].c_str()).y;
            ImGui::SetCursorPos(ImVec2(text_x, start.y + std::max(pad, (row_h - text_h) * 0.5f)));
            ImGui::TextUnformatted(list_items[i].c_str());
            ImGui::SetCursorPos(end);
        }
        if (selected && list_scroll) {
            ImGui::SetScrollHereY(0.5f);
        }
        ImGui::Separator();
        ImGui::PopID();
    }
    list_scroll = false;
    ImGui::EndChild();
    ImGui::Separator();
    if (list_confirm >= 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f),
                           "Apagar este save?   Enter / X (A): sim    Esc / O (B): nao");
    } else if (list_first_deletable >= static_cast<int>(list_items.size())) {  // sotc: YES/NO
        ImGui::TextDisabled(
            "Setas / direcional: escolher    Enter / X (A): confirmar    "
            "Esc / O (B): nao");
    } else {
        ImGui::TextDisabled(
            "Arrows / D-pad: Select    Enter / Cross (A): Confirm    "
            "Esc / Circle (B): Back    Del / Triangle (Y): Delete");
    }
    ImGui::End();
}

// sotc: the port's loading screen while the game shows nothing (boot, shader cache, long loads):
// the title, a turning arc and "Loading…" in the launcher's language, over a dark backdrop.
void LoadingScreen() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    // sotc: a hitch of a second or two in play only dims the picture; after 3 s without a game
    // frame (boot, shader cache, long loads) the backdrop turns opaque within half a second, so the
    // game's last frame does not show through looking frozen.
    const long long stall = NowMs() - last_flip_ms.load(std::memory_order_relaxed);
    ImGui::SetNextWindowBgAlpha(std::clamp(0.55f + float(stall - 3000) / 500.0f * 0.45f, 0.55f, 1.0f));
    ImGui::Begin("##loading", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 size = viewport->WorkSize;
    const ImVec2 origin = viewport->WorkPos;
    const float unit = size.y / 1080.0f;
    const ImU32 dim = IM_COL32(150, 150, 150, 255);
    const float t = float(NowMs() % 1000000) / 1000.0f;
    // The title breathes slowly (gold, 65-100%).
    const char* title = "SHADOW OF THE COLOSSUS";
    const float title_px = 46.0f * unit;
    const ImVec2 title_size = ImGui::GetFont()->CalcTextSizeA(title_px, FLT_MAX, 0.0f, title);
    const int glow = int(255.0f * (0.825f + 0.175f * std::sin(t * 2.0f)));
    const ImU32 gold = IM_COL32(214, 184, 120, glow);
    const float title_y = origin.y + size.y * 0.40f;
    draw->AddText(ImGui::GetFont(), title_px, ImVec2(origin.x + (size.x - title_size.x) * 0.5f, title_y), gold, title);
    // A turning arc under the title, with a faint full ring behind it.
    const ImVec2 centre(origin.x + size.x * 0.5f, title_y + title_px + 70.0f * unit);
    const float radius = 22.0f * unit;
    draw->AddCircle(centre, radius, IM_COL32(214, 184, 120, 50), 48, 3.0f * unit);
    draw->PathArcTo(centre, radius, t * 5.0f, t * 5.0f + 1.6f, 32);
    draw->PathStroke(IM_COL32(214, 184, 120, 255), 0, 3.5f * unit);
    // "Loading" with moving dots.
    char text[64];
    const int dots = int(t * 2.5f) % 4;
    std::snprintf(text, sizeof(text), "%s%.*s", SotcUi::T("Carregando", "Loading"), dots, "...");
    const float text_px = 24.0f * unit;
    const ImVec2 full =
        ImGui::GetFont()->CalcTextSizeA(text_px, FLT_MAX, 0.0f, SotcUi::T("Carregando...", "Loading..."));
    draw->AddText(ImGui::GetFont(), text_px, ImVec2(centre.x - full.x * 0.5f, centre.y + radius + 22.0f * unit), dim,
                  text);
    // While the shader cache is read at boot: a bar with the percentage.
    const u32 total = SotcStats::warmup_total.load(std::memory_order_relaxed);
    if (total > 0) {
        const u32 done = std::min(SotcStats::warmup_done.load(std::memory_order_relaxed), total);
        const float frac = float(done) / float(total);
        const float bar_w = size.x * 0.4f, bar_h = 10.0f * unit;
        const ImVec2 bar0(origin.x + (size.x - bar_w) * 0.5f, centre.y + radius + 70.0f * unit);
        draw->AddRectFilled(bar0, ImVec2(bar0.x + bar_w, bar0.y + bar_h), IM_COL32(60, 60, 64, 255), bar_h * 0.5f);
        draw->AddRectFilled(bar0, ImVec2(bar0.x + bar_w * frac, bar0.y + bar_h), gold, bar_h * 0.5f);
        char line[128];
        std::snprintf(line, sizeof(line), "%s %d%%  (%u / %u)", SotcUi::T("Carregando shaders…", "Loading shaders…"),
                      int(frac * 100.0f + 0.5f), done, total);
        const float line_px = 22.0f * unit;
        const ImVec2 line_size = ImGui::GetFont()->CalcTextSizeA(line_px, FLT_MAX, 0.0f, line);
        draw->AddText(ImGui::GetFont(), line_px,
                      ImVec2(origin.x + (size.x - line_size.x) * 0.5f, bar0.y + bar_h + 14.0f * unit), dim, line);
    }
    ImGui::End();
}

std::atomic<const char*> upscaler_label{nullptr};

// sotc: the upscaler shown while comparing DLSS with FSR1 (F9, vk_dlssg.cpp), top right,
// below the FPS counter when it is shown (fps_bottom: its lower edge this frame, else 0).
void UpscalerLabel(const char* label, float fps_bottom) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    const float top = fps_bottom > 0.0f ? fps_bottom + pad * 0.5f : viewport->WorkPos.y + pad;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - pad, top), ImGuiCond_Always,
                            ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.5f);
    ImGui::Begin("##upscaler", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::Text("%s  (F9)", label);
    ImGui::End();
}

float FpsCounter() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - pad, viewport->WorkPos.y + pad),
                            ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.5f);
    ImGui::Begin("##fps", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    // Latest frames in order, oldest first.
    float frames[kHistory];
    for (int i = 0; i < hist_count; ++i) {
        frames[i] = frame_hist[(hist_pos - hist_count + i + kHistory) % kHistory];
    }
    const float target = TargetMs();
    float sum = 0.0f, worst = 0.0f;
    int late = 0;
    for (int i = 0; i < hist_count; ++i) {
        sum += frames[i];
        worst = std::max(worst, frames[i]);
        late += frames[i] > target * 1.1f;
    }
    float sorted[kHistory];
    std::copy(frames, frames + hist_count, sorted);
    std::sort(sorted, sorted + hist_count);
    const float p99 = hist_count ? sorted[std::min(hist_count - 1, hist_count * 99 / 100)] : 0.0f;
    const float avg_fps = sum > 0.0f ? 1000.0f * hist_count / sum : 0.0f;
    const float seconds = sum / 1000.0f;

    const ImVec4 green(0.45f, 0.9f, 0.45f, 1.0f), yellow(1.0f, 0.82f, 0.3f, 1.0f), red(1.0f, 0.4f, 0.35f, 1.0f),
        grey(0.7f, 0.7f, 0.7f, 1.0f);
    const auto rate_color = [&](float ms) { return ms <= target * 1.1f ? green : ms <= target * 1.6f ? yellow : red; };
    const float now_ms = frame_ms_avg;
    ImGui::TextColored(rate_color(now_ms), "%.0f FPS", now_ms > 0.0f ? 1000.0f / now_ms : 0.0f);
    ImGui::SameLine();
    ImGui::TextColored(grey, SotcUi::T("%.1f ms   alvo %.0f FPS", "%.1f ms   target %.0f FPS"), now_ms,
                       1000.0f / target);

    // Frame time graph, 0 to 2.2x the target, with the target line.
    const float graph_max = target * 2.2f;
    const ImVec2 graph_size(260.0f * base_scale, 54.0f * base_scale);
    ImGui::PushStyleColor(ImGuiCol_PlotLines, late ? yellow : green);
    ImGui::PlotLines("##frametimes", frames, hist_count, 0, nullptr, 0.0f, graph_max, graph_size);
    ImGui::PopStyleColor();
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    const float y = hi.y - (hi.y - lo.y) * (target / graph_max);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(lo.x, y), ImVec2(hi.x, y), IM_COL32(120, 200, 255, 160), 1.0f);

    ImGui::Text(SotcUi::T("%.0f s: média %.1f | 1%% low %.1f | pior %.0f ms",
                          "%.0f s: avg %.1f | 1%% low %.1f | worst %.0f ms"),
                seconds, avg_fps, p99 > 0.0f ? 1000.0f / p99 : 0.0f, worst);
    ImGui::TextColored(late ? (late > 3 ? red : yellow) : green, SotcUi::T("Atrasados: %d", "Late: %d"), late);
    ImGui::SameLine();
    ImGui::TextColored(
        grey,
        SotcUi::T("| sessão %llu (%.1f%%), travadas >50 ms %llu", "| session %llu (%.1f%%), stutters >50 ms %llu"),
        static_cast<unsigned long long>(session_late), session_frames ? 100.0 * session_late / session_frames : 0.0,
        static_cast<unsigned long long>(session_stutters));
    if (SotcStats::kFpsLog) {
        ImGui::TextColored(grey, "CPU %.0f cmds/image | relectures GPU %.0f/s (%.0f ms/s)",
                           SotcStats::ov_cmds_per_frame.load(), SotcStats::ov_readbacks_per_s.load(),
                           SotcStats::ov_readback_ms_per_s.load());
        const int cause = SotcStats::ov_worst_cause.load();
        ImGui::TextColored(grey, "Shaders compiles %u (5 s), %llu session", SotcStats::ov_compiles_window.load(),
                           static_cast<unsigned long long>(SotcStats::ov_compiles_total.load()));
        if (cause >= 0) {
            ImGui::SameLine();
            ImGui::TextColored(grey, SotcUi::T("| pior quadro: %s %.0f ms", "| worst frame: %s %.0f ms"),
                               SotcStats::kFrameCauseNames[cause], SotcStats::ov_worst_cause_ms.load());
        }
    }
    // Frame generation (vk_framegen.h): DLSS-G (vk_dlssg.cpp) or FSR 3 (vk_fsrfg.cpp).
    switch (Vulkan::FrameGen::Current()) {
        case Vulkan::FrameGen::Mode::Off:
            ImGui::TextColored(grey, SotcUi::T("Geração de quadros: desligada", "Frame generation: off"));
            break;
        case Vulkan::FrameGen::Mode::Dlss:
            if (const int fg = SotcStats::ov_fg_state.load(std::memory_order_relaxed); fg == 1) {
                const uint32_t shown = SotcStats::ov_fg_frames.load(std::memory_order_relaxed);
                const uint32_t n = shown ? shown : 2;
                ImGui::TextColored(green, SotcUi::T("DLSS-G x%u: ~%.0f FPS na tela", "DLSS-G x%u: ~%.0f FPS shown"), n,
                                   avg_fps * n);
            } else if (fg == 2) {
                ImGui::TextColored(red, "DLSS-G : erreur (statut %#x)",
                                   SotcStats::ov_fg_status.load(std::memory_order_relaxed));
            } else {
                ImGui::TextColored(grey,
                                   SotcUi::T("DLSS-G: aguardando (sem cena 3D)", "DLSS-G: waiting (no 3D scene)"));
            }
            break;
        case Vulkan::FrameGen::Mode::Fsr:
            if (const int fg = SotcStats::ov_fsr_state.load(std::memory_order_relaxed); fg == 1) {
                ImGui::TextColored(green, SotcUi::T("FSR 3 x2: ~%.0f FPS na tela", "FSR 3 x2: ~%.0f FPS shown"),
                                   avg_fps * 2);
            } else if (fg == 2) {
                ImGui::TextColored(red, "FSR 3 : erreur (voir le journal)");
            } else {
                ImGui::TextColored(grey, SotcUi::T("FSR 3: aguardando (sem cena 3D)", "FSR 3: waiting (no 3D scene)"));
            }
            break;
    }
    if (const uint64_t vram = SotcStats::vram_used.load(std::memory_order_relaxed)) {
        ImGui::TextColored(grey, "VRAM %.1f / %.1f Go", vram / 1073741824.0,
                           SotcStats::vram_budget.load(std::memory_order_relaxed) / 1073741824.0);
        ImGui::SameLine();
    }
    ImGui::TextDisabled(
        SotcUi::T("F7: %s   F8: geração de quadros   F10: esconder", "F7: %s   F8: frame generation   F10: hide"),
        FpsModeName(FpsMode()));
    const float bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
    ImGui::End();
    return bottom;
}

// sotc-android: SOTC_PERF_BAR=1, a one-line bar across the top of the screen (the launcher's
// "Mostrar FPS"): FPS and frame time graph, the game's CPU use, GPU busy, RAM in use, video memory,
// battery and the time. System figures are read once a second.
// L3 + R3 on the pad shows and hides it (bbgpu_toggle_perf_bar, from runtime_pad.c).
std::atomic<bool> perf_bar_on{[] {
    const char* v = std::getenv("SOTC_PERF_BAR");
    return v && v[0] != '0';
}()};

bool PerfBarOn() {
    return perf_bar_on.load(std::memory_order_relaxed);
}

struct PerfSample {
    float cpu = -1, gpu = -1, ram_gb = -1, ram_total_gb = -1;
    int batt = -1;
};

PerfSample SamplePerf() {
    static PerfSample last;
    static auto last_time = std::chrono::steady_clock::time_point{};
    static unsigned long long last_ticks = 0;
    const auto now = std::chrono::steady_clock::now();
    if (now - last_time < std::chrono::seconds(1)) {
        return last;
    }
    const double wall = std::chrono::duration<double>(now - last_time).count();
    const bool first = last_time == std::chrono::steady_clock::time_point{};
    last_time = now;
    const auto read_file = [](const char* path, char* buf, size_t size) {
        FILE* f = std::fopen(path, "r");
        if (!f) return false;
        const size_t n = std::fread(buf, 1, size - 1, f);
        std::fclose(f);
        buf[n] = 0;
        return n > 0;
    };
    char buf[2048];
#ifndef _WIN32
    // The game's CPU time (utime + stime, fields 14-15) over all cores.
    if (read_file("/proc/self/stat", buf, sizeof(buf))) {
        if (const char* p = std::strrchr(buf, ')')) {
            unsigned long long utime = 0, stime = 0;
            if (std::sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &utime, &stime) == 2) {
                const unsigned long long ticks = utime + stime;
                const long hz = sysconf(_SC_CLK_TCK);
                const long cores = sysconf(_SC_NPROCESSORS_ONLN);
                if (!first && wall > 0 && hz > 0 && cores > 0) {
                    last.cpu = float(100.0 * double(ticks - last_ticks) / hz / wall / cores);
                }
                last_ticks = ticks;
            }
        }
    }
#endif
    if (read_file("/sys/class/kgsl/kgsl-3d0/gpubusy", buf, sizeof(buf))) {
        unsigned long long busy = 0, total = 0;
        if (std::sscanf(buf, "%llu %llu", &busy, &total) == 2 && total) {
            last.gpu = float(100.0 * double(busy) / double(total));
        }
    }
    if (read_file("/proc/meminfo", buf, sizeof(buf))) {
        unsigned long long total = 0, avail = 0;
        if (const char* t = std::strstr(buf, "MemTotal:")) std::sscanf(t + 9, "%llu", &total);
        if (const char* a = std::strstr(buf, "MemAvailable:")) std::sscanf(a + 13, "%llu", &avail);
        if (total) {
            last.ram_total_gb = float(total / 1048576.0);
            last.ram_gb = float((total - avail) / 1048576.0);
        }
    }
    if (read_file("/sys/class/power_supply/battery/capacity", buf, sizeof(buf))) {
        last.batt = std::atoi(buf);
    }
    return last;
}

// sotc: the session's start (the library loads when the game starts): the bar's play time.
const auto session_start = std::chrono::steady_clock::now();

void PerfBar() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const PerfSample s = SamplePerf();
    ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * base_scale, 3.0f * base_scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##perfbar", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize);
    const ImVec4 white(0.95f, 0.95f, 0.95f, 1.0f), cyan(0.45f, 0.8f, 1.0f, 1.0f), green(0.45f, 0.9f, 0.45f, 1.0f),
        yellow(1.0f, 0.82f, 0.3f, 1.0f), red(1.0f, 0.4f, 0.35f, 1.0f), pink(0.95f, 0.55f, 0.9f, 1.0f),
        violet(0.7f, 0.6f, 1.0f, 1.0f), grey(0.55f, 0.55f, 0.55f, 1.0f);
    const float target = TargetMs();
    const float ms = frame_ms_avg;
    const float fps = ms > 0.0f ? 1000.0f / ms : 0.0f;
    const ImVec4 fps_color = ms <= target * 1.1f ? green : ms <= target * 1.6f ? yellow : red;
    const auto sep = [&] {
        ImGui::SameLine();
        ImGui::TextColored(grey, "|");
        ImGui::SameLine();
    };
    ImGui::TextColored(fps_color, "%.0f FPS", fps);
    ImGui::SameLine();
    float frames[kHistory];
    for (int i = 0; i < hist_count; ++i) {
        frames[i] = frame_hist[(hist_pos - hist_count + i + kHistory) % kHistory];
    }
    ImGui::PushStyleColor(ImGuiCol_PlotLines, fps_color);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    float worst = target * 2.0f;
    for (int i = 0; i < hist_count; ++i) {
        worst = std::max(worst, frames[i]);
    }
    ImGui::PlotLines("##perfbar_frames", frames, hist_count, 0, nullptr, 0.0f, worst * 1.15f,
                     ImVec2(140.0f * base_scale, ImGui::GetTextLineHeight()));
    ImGui::PopStyleColor(2);
    sep();
    ImGui::TextColored(cyan, "CPU");
    ImGui::SameLine();
    s.cpu >= 0 ? ImGui::TextColored(white, "%.0f%%", s.cpu) : ImGui::TextColored(white, "--");
    sep();
    ImGui::TextColored(green, "GPU");
    ImGui::SameLine();
    s.gpu >= 0 ? ImGui::TextColored(white, "%.0f%%", s.gpu) : ImGui::TextColored(white, "--");
    sep();
    ImGui::TextColored(pink, "RAM");
    ImGui::SameLine();
    s.ram_gb >= 0 ? ImGui::TextColored(white, "%.1f/%.1f GB", s.ram_gb, s.ram_total_gb)
                  : ImGui::TextColored(white, "--");
    sep();
    ImGui::TextColored(violet, "VRAM");
    ImGui::SameLine();
    ImGui::TextColored(white, "%.1f GB", SotcStats::vram_used.load(std::memory_order_relaxed) / 1073741824.0);
    if (s.batt >= 0) {
        sep();
        ImGui::TextColored(yellow, "BATT");
        ImGui::SameLine();
        ImGui::TextColored(white, "%d%%", s.batt);
    }
    // sotc: the session's play time (since the game started) and the port's version.
    sep();
    const long long secs =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - session_start).count();
    ImGui::TextColored(cyan, "%s", L("JOGO", "PLAY"));
    ImGui::SameLine();
    ImGui::TextColored(white, "%lld:%02lld:%02lld", secs / 3600, (secs / 60) % 60, secs % 60);
    static const std::string port_version = [] {
        const char* v = std::getenv("SOTC_PORT_VERSION");
        return std::string("v") + (v && *v ? v : "?");
    }();
    sep();
    ImGui::TextColored(grey, "%s", port_version.c_str());
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void Toast() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 24.0f * base_scale),
        ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.7f);
    ImGui::Begin("##toast", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::SetWindowFontScale(1.3f);
    ImGui::TextUnformatted(toast_text.c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::End();
}

// ---- the quick drawer (the side menu, as the Eden emulator's) --------------------------------
// sotc: a panel that slides in from the left edge of the screen with the settings that apply at
// once: the FPS bar, the FSR 1 upscaler, the sharpness, the texture quality, the frame rate, the
// frame pacing and the far shadows. Opened with a swipe from the left edge (touch), with the
// handle on the edge (mouse) or with L3 + R3 (controller); a tap on a row changes its value and
// the choice goes to the launcher's settings, as in the full menu.

struct DrawerState {
    int row = 0;            // the row the controller has chosen
    bool press = false;     // the pointer is down
    bool can_drag = false;  // the press may drag the drawer (it started at the edge)
    bool dragged = false;   // the press became a swipe
    float press_x = 0.0f, press_y = 0.0f;
    float x = 0.0f, y = 0.0f;  // the pointer, as a fraction of the screen
    bool tap = false;          // a tap happened
    float tap_x = 0.0f, tap_y = 0.0f;
    float scroll = 0.0f;      // sotc: the rows' scroll, in pixels of the image (DrawDrawer clamps it)
    float last_y = 0.0f;      // the pointer's last y while scrolling (fraction of the screen)
    bool scrolling = false;   // the press became a vertical drag inside the open drawer
    float scroll_frac = 0.0f; // scroll requested by the gesture, as a fraction of the screen height
};
DrawerState drawer;  // under imgui_mutex

struct DrawerRow {
    std::string label;
    std::vector<std::string> values;
    std::function<int()> get;
    std::function<void(int)> set;
    bool action = false;  // the row opens the full menu
    bool help = false;    // the row opens the help panel
    std::string section;  // sotc: a section title shown above this row (empty: none)
};

std::vector<DrawerRow> drawer_rows;
int drawer_rows_lang = -1;
bool drawer_help_open = false;  // the help panel inside the drawer

// sotc: the drawer (SOTC_DRAWER=0 turns it off).
bool DrawerEnabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("SOTC_DRAWER");
        return !(v && v[0] == '0');
    }();
    return enabled;
}

void BuildDrawerRows();  // the rows of the drawer (below)
// sotc: the on-screen touch controls (Touch, below): the mode and the layout editor.
int TouchModeGet();
void TouchModeSet(int value);
void TouchEditBegin();

// sotc: the FPS bar (the Android performance bar): shown or hidden, and kept as the launcher's
// choice.
void SetPerfBar(bool on) {
    perf_bar_on.store(on, std::memory_order_relaxed);
    SaveLauncherSetting("show_fps", on ? "true" : "false");
    SotcEvent::Log("MENU", "%s",
                   on ? SotcUi::T("Barra de desempenho mostrada", "Performance bar shown")
                      : SotcUi::T("Barra de desempenho escondida", "Performance bar hidden"));
}

void SetDrawerOpen(bool value) {
    if (drawer_open.exchange(value) == value) {
        return;
    }
    // The drawer and the full menu are never open at the same time.
    if (value && menu_open.load(std::memory_order_relaxed)) {
        SetOpen(false);
    }
    drawer.tap = false;  // the tap that opened it is not a tap on a row
    drawer_help_open = false;  // close help panel when drawer opens/closes
    if (value && drawer_rows_lang != MenuLanguage()) {
        BuildDrawerRows();  // the rows are needed as soon as it opens (the controller may use them)
    }
    SotcEvent::Log("MENU", "%s",
                   value ? SotcUi::T("Menu rápido aberto", "Quick menu opened")
                         : SotcUi::T("Menu rápido fechado", "Quick menu closed"));
}

// macadamia: "Report a problem": the picture must show the game, not this menu. So the drawer goes at once, and the activity is asked
// (GameActivity.reportProblem) after a few pictures without it. Counted by Render, on the present thread.
std::atomic<int> report_in{0};

void AskForReport() {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = env ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
    if (!activity) {
        return;
    }
    jclass type = env->GetObjectClass(activity);
    if (jmethodID method = env->GetMethodID(type, "reportProblem", "()V")) {
        env->CallVoidMethod(activity, method);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
}

// sotc: the drawer's rows: the settings that apply at once (the full menu has all of them).
void BuildDrawerRows() {
    drawer_rows.clear();
    drawer_rows_lang = MenuLanguage();
    drawer_rows.push_back({"FPS",
                           {L("30 FPS", "30 FPS"), "60 FPS", L("Ilimitado", "Unlimited")},
                           [] { return FpsMode(); },
                           [](int i) { SetFpsMode(i); }});
    drawer_rows.push_back({L("Monitor de FPS", "FPS monitor"),
                           {L("Escondido", "Hidden"), L("Mostrado", "Shown")},
                           [] { return PerfBarOn() ? 1 : 0; },
                           [](int i) { SetPerfBar(i != 0); }});
    drawer_rows.push_back({L("Ampliação", "Upscaling"),
                           {"FSR 1", "Bilinear"},
                           [] { return UpscalerNow(); },
                           [](int i) { SetUpscaler(i); }});
    drawer_rows.push_back({L("Nitidez (RCAS)", "Sharpening (RCAS)"),
                           {L("Alta", "High"), L("Média", "Medium"), L("Baixa", "Low"), L("Desligada", "Off")},
                           [] { return RcasNow(); },
                           [](int i) { SetRcas(i); }});
    drawer_rows.push_back({L("Texturas", "Textures"),
                           {L("Desligada", "Off"), L("Alta", "High"), L("Máxima", "Maximum")},
                           [] { return TextureLevelNow(); },
                           [](int i) { SetTextureLevel(i); }});
    drawer_rows.push_back({L("Ritmo dos quadros", "Frame pacing"),
                           {L("Vblank", "Vblank"), L("Suave", "Smooth")},
                           [] { return SotcFpsCap::flip_pacer.load(std::memory_order_relaxed) ? 1 : 0; },
                           [](int i) {
                               if ((i == 1) != SotcFpsCap::flip_pacer.load(std::memory_order_relaxed)) {
                                   SotcFpsCap::TogglePacer();
                               }
                           }});
    drawer_rows.push_back({L("Sombras distantes", "Far shadows"),
                           {L("Desligado", "Off"), L("Ligado", "On")},
                           [] { return ShadowReuseNow(); },
                           [](int i) {
                               SotcLive::shadow_reuse.store(i, std::memory_order_relaxed);
                               SaveLauncherSetting("shadow_reuse", i ? "true" : "false");
                           }});
    drawer_rows.push_back({L("Controles na tela", "Touch controls"),
                           {L("Automático", "Automatic"), L("Sempre", "Always"), L("Desligados", "Off")},
                           [] { return TouchModeGet(); },
                           [](int i) { TouchModeSet(i); }});
    drawer_rows.push_back({L("Posição dos controles", "Controls layout"),
                           {L("Editar", "Edit")},
                           [] { return 0; },
                           [](int) { TouchEditBegin(); },
                           true});
    drawer_rows.push_back(
        {L("Menu completo", "Full menu"), {L("Abrir", "Open")}, [] { return 0; }, [](int) { SetOpen(true); }, true});
    // Help row: opens the help panel with FAQ and GitHub link
    drawer_rows.push_back(
        {L("Ajuda", "Help"), {L("Abrir", "Open")}, [] { return 0; }, [](int) { drawer_help_open = true; }, false, true});
    drawer_rows.push_back({L("Relatar um problema", "Report a problem"),
                           {L("Salvar um relatório", "Save a report")},
                           [] { return 0; },
                           [](int) {
                               SetDrawerOpen(false);
                               drawer_anim.store(0.0f, std::memory_order_relaxed);
                               report_in.store(5, std::memory_order_relaxed);
                           },
                           true});
    // sotc: the sections, as the Daedalus side menu.
    drawer_rows[0].section = L("VÍDEO E DESEMPENHO", "VIDEO AND PERFORMANCE");
    drawer_rows[7].section = L("CONTROLES", "CONTROLS");
    drawer_rows[9].section = L("MAIS", "MORE");
}

// sotc: the drawer's layout, in the pixels of the image. Laid out as the Daedalus port's side menu:
// a full-height panel, gold section titles, and per row an icon, the name and its value below.
struct DrawerLayout {
    float panel_w = 0.0f, panel_y = 0.0f, panel_h = 0.0f;
    float header_h = 0.0f, row_h = 0.0f, gap = 0.0f, section_h = 0.0f, footer_h = 0.0f;
    float handle_w = 0.0f, handle_h = 0.0f;
};

DrawerLayout DrawerLayoutFor(float W, float H) {
    if (drawer_rows_lang != MenuLanguage()) {
        BuildDrawerRows();
    }
    const float u = std::max(0.5f, std::min(W / 1920.0f, H / 1080.0f));
    DrawerLayout l;
    l.panel_w = 880.0f * u;
    l.header_h = 76.0f * u;
    l.row_h = 104.0f * u;
    l.gap = 0.0f;
    l.section_h = 58.0f * u;
    l.footer_h = 56.0f * u;
    l.handle_w = 32.0f * u;  // wider handle: easier to find and tap
    l.handle_h = 150.0f * u;
    l.panel_y = 0.0f;
    l.panel_h = H;
    return l;
}

// sotc: where each row and section title sits (y from the panel's top), for drawing and taps.
struct DrawerItem {
    int row;        // -1: a section title
    float y, h;
};
std::vector<DrawerItem> DrawerItems(const DrawerLayout& l) {
    std::vector<DrawerItem> items;
    float y = l.header_h;
    for (size_t i = 0; i < drawer_rows.size(); ++i) {
        if (!drawer_rows[i].section.empty()) {
            items.push_back({-1 - int(i), y, l.section_h});
            y += l.section_h;
        }
        items.push_back({int(i), y, l.row_h});
        y += l.row_h + l.gap;
    }
    return items;
}

// sotc: the choice list of a row (as Daedalus's dialog): -1 none.
int drawer_pick = -1;

// sotc: the drawer's value: the next (or the previous) one of the chosen row.
void DrawerStep(int step) {
    if (drawer.row < 0 || drawer.row >= int(drawer_rows.size())) {
        return;
    }
    DrawerRow& row = drawer_rows[size_t(drawer.row)];
    if (row.action) {
        row.set(0);
        return;
    }
    if (row.help) {
        drawer_help_open = true;
        return;
    }
    const int count = int(row.values.size());
    int now = row.get();
    if (now < 0 || now >= count) {
        now = 0;
    }
    row.set((now + step + count) % count);
}

// sotc: the choice list's box (centred on the screen).
struct PickBox {
    float x, y, w, h, title_h, item_h, cancel_h;
};
PickBox DrawerPickBox(float W, float H, float u, size_t count) {
    PickBox b;
    b.w = 940.0f * u;
    b.title_h = 104.0f * u;
    b.item_h = 96.0f * u;
    b.cancel_h = 96.0f * u;
    b.h = b.title_h + b.item_h * float(count) + b.cancel_h;
    b.x = (W - b.w) * 0.5f;
    b.y = std::max(8.0f * u, (H - b.h) * 0.5f);
    return b;
}

// sotc: a row's icon: sliders for a setting, a triangle for an action, a "?" for help.
void DrawRowIcon(ImDrawList* d, ImVec2 c, float u, const DrawerRow& row, ImU32 color) {
    if (row.help) {
        d->AddCircle(c, 13.0f * u, color, 0, 2.0f * u);
        const ImVec2 qs = MeasureText(17.0f * u, "?");
        PutText(d, 17.0f * u, ImVec2(c.x - qs.x * 0.5f, c.y - qs.y * 0.5f), color, "?");
    } else if (row.action) {
        d->AddTriangleFilled(ImVec2(c.x - 8.0f * u, c.y - 11.0f * u), ImVec2(c.x - 8.0f * u, c.y + 11.0f * u),
                             ImVec2(c.x + 11.0f * u, c.y), color);
    } else {
        const float w = 15.0f * u;
        const float knob[3] = {-5.0f, 6.0f, -2.0f};
        for (int i = 0; i < 3; ++i) {
            const float ly = c.y + (float(i) - 1.0f) * 9.0f * u;
            d->AddLine(ImVec2(c.x - w, ly), ImVec2(c.x + w, ly), color, 2.2f * u);
            const float kx = c.x + knob[i] * u;
            d->AddRectFilled(ImVec2(kx - 2.5f * u, ly - 5.0f * u), ImVec2(kx + 2.5f * u, ly + 5.0f * u), color,
                             1.0f * u);
        }
    }
}

// sotc: the drawer: the panel that slides in from the left edge, the handle that opens it, the tap
// that opens a row's choice list (or runs its action). Present thread (under imgui_mutex).
void DrawDrawer() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->WorkPos;
    const float W = vp->WorkSize.x, H = vp->WorkSize.y;
    const float u = std::max(0.5f, std::min(W / 1920.0f, H / 1080.0f));
    const DrawerLayout l = DrawerLayoutFor(W, H);
    const std::vector<DrawerItem> items = DrawerItems(l);
    // sotc: the rows scroll between the top line and the footer (big text on small phones).
    const float view_top = l.header_h, view_bottom = l.panel_h - l.footer_h;
    const float content_end = items.empty() ? 0.0f : items.back().y + items.back().h + 8.0f * u;
    const float max_scroll = std::max(0.0f, content_end - view_bottom);
    drawer.scroll += drawer.scroll_frac * H;
    drawer.scroll_frac = 0.0f;
    static int shown_row = -1;  // the controller's row is kept in view when it changes
    if (drawer.row != shown_row) {
        shown_row = drawer.row;
        for (const DrawerItem& it : items) {
            if (it.row != drawer.row) {
                continue;
            }
            const float top = it.y - drawer.scroll, bottom = top + it.h;
            if (top < view_top) {
                drawer.scroll -= view_top - top;
            } else if (bottom > view_bottom) {
                drawer.scroll += bottom - view_bottom;
            }
        }
    }
    drawer.scroll = std::clamp(drawer.scroll, 0.0f, max_scroll);

    // The slide: the panel comes in from the left edge.
    const bool open = drawer_open.load(std::memory_order_relaxed);
    if (!open) {
        drawer_pick = -1;
    }
    float anim = drawer_anim.load(std::memory_order_relaxed);
    anim += ((open ? 1.0f : 0.0f) - anim) * std::min(1.0f, ImGui::GetIO().DeltaTime * 10.0f);
    drawer_anim.store(anim, std::memory_order_relaxed);

    ImGui::SetNextWindowPos(o);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##sotc_drawer", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse |
                     ImGuiWindowFlags_NoInputs);
    ImDrawList* d = ImGui::GetWindowDrawList();

    // The tap: the handle opens the drawer, a row opens its choice list, a tap outside closes it.
    if (drawer.tap) {
        drawer.tap = false;
        const float tx = drawer.tap_x * W, ty = drawer.tap_y * H;
        if (!open) {
            if (tx <= l.handle_w + 16.0f * u) {
                SetDrawerOpen(true);
            }
        } else if (drawer_pick >= 0 && drawer_pick < int(drawer_rows.size())) {
            DrawerRow& row = drawer_rows[size_t(drawer_pick)];
            const PickBox b = DrawerPickBox(W, H, u, row.values.size());
            const float lx = tx - o.x, ly = ty - o.y;
            if (lx >= b.x && lx <= b.x + b.w && ly >= b.y && ly <= b.y + b.h) {
                const float iy = ly - (b.y + b.title_h);
                if (iy >= 0.0f && iy < b.item_h * float(row.values.size())) {
                    row.set(int(iy / b.item_h));
                }
                drawer_pick = -1;  // a choice or "cancel"
            } else {
                drawer_pick = -1;
            }
        } else if (drawer_help_open) {
            // Help panel tap handling
            const float panel_x = o.x - l.panel_w * (1.0f - anim);
            const float panel_y = o.y + l.panel_y;
            const float help_w = l.panel_w * 0.92f;
            const float help_h = l.panel_h * 0.85f;
            const float help_x = panel_x + (l.panel_w - help_w) * 0.5f;
            const float help_y = panel_y + (l.panel_h - help_h) * 0.5f;
            const float close_size = 40.0f * u;
            const float close_x = help_x + help_w - close_size;
            const float close_y = help_y;
            if (tx >= close_x && tx <= close_x + close_size && ty >= close_y && ty <= close_y + close_size) {
                drawer_help_open = false;
            } else if (tx < help_x || tx > help_x + help_w || ty < help_y || ty > help_y + help_h) {
                drawer_help_open = false;
            }
            const float btn_h = 48.0f * u;
            const float btn_w = help_w * 0.7f;
            const float btn_x = help_x + (help_w - btn_w) * 0.5f;
            const float btn_y = help_y + help_h - btn_h - 20.0f * u;
            if (tx >= btn_x && tx <= btn_x + btn_w && ty >= btn_y && ty <= btn_y + btn_h) {
#ifndef _WIN32
                toast_text = L("Copie o link: https://github.com/AjncSystem/ShadowOfTheColossus-Android",
                               "Copy link: https://github.com/AjncSystem/ShadowOfTheColossus-Android");
                toast_until_ms.store(NowMs() + 4000, std::memory_order_relaxed);
#endif
            }
        } else {
            const float panel_x = o.x - l.panel_w * (1.0f - anim);
            const float panel_y = o.y + l.panel_y;
            if (tx >= panel_x && tx <= panel_x + l.panel_w && ty >= panel_y && ty <= panel_y + l.panel_h) {
                for (const DrawerItem& it : items) {
                    const float iy = panel_y + it.y - drawer.scroll;
                    if (it.row < 0 || ty < iy || ty >= iy + it.h || ty < panel_y + view_top ||
                        ty >= panel_y + view_bottom) {
                        continue;
                    }
                    DrawerRow& row = drawer_rows[size_t(it.row)];
                    drawer.row = it.row;
                    if (row.action) {
                        row.set(0);
                    } else if (row.help) {
                        drawer_help_open = true;
                    } else {
                        drawer_pick = it.row;  // the choice list
                    }
                    break;
                }
            } else {
                SetDrawerOpen(false);
            }
        }
    }

    if (anim > 0.001f) {
        const float panel_x = o.x - l.panel_w * (1.0f - anim);
        const float panel_y = o.y + l.panel_y;
        const ImVec2 pa(panel_x, panel_y), pb(panel_x + l.panel_w, panel_y + l.panel_h);
        // The game behind, dimmed.
        d->AddRectFilled(o, ImVec2(o.x + W, o.y + H), IM_COL32(8, 10, 12, (int)(120.0f * anim)));

        if (drawer_help_open) {
            const float help_w = l.panel_w * 0.92f;
            const float help_h = l.panel_h * 0.85f;
            const float help_x = panel_x + (l.panel_w - help_w) * 0.5f;
            const float help_y = panel_y + (l.panel_h - help_h) * 0.5f;
            const ImVec2 ha(help_x, help_y), hb(help_x + help_w, help_y + help_h);
            d->AddRectFilled(ha, hb, IM_COL32(20, 22, 26, 250), 12.0f * u);
            d->AddRect(ha, hb, Pal::GoldDeep, 12.0f * u, 0, 1.5f * u);
            const float close_size = 40.0f * u;
            const ImVec2 ca(help_x + help_w - close_size, help_y), cb(help_x + help_w, help_y + close_size);
            d->AddRectFilled(ca, cb, IM_COL32(180, 60, 60, 200), 10.0f * u, ImDrawFlags_RoundCornersTopRight);
            const ImVec2 cs = MeasureText(20.0f * u, "✕");
            PutText(d, 20.0f * u, ImVec2(ca.x + (close_size - cs.x) * 0.5f, ca.y + (close_size - cs.y) * 0.5f),
                    IM_COL32(255, 255, 255, 255), "✕");
            PutText(d, 26.0f * u, ImVec2(help_x + 24.0f * u, help_y + 20.0f * u), Pal::GoldBright,
                    L("Ajuda e Suporte", "Help & Support"));
            float content_y = help_y + 64.0f * u;
            const float content_w = help_w - 48.0f * u;
            const float text_px = 17.0f * u;
            const char* help_lines[] = {
                L("• Deslize da borda esquerda ou toque no handle para abrir este menu",
                  "• Swipe from left edge or tap handle to open this menu"),
                L("• L3 + R3 no controle abre/fecha o menu rápido", "• L3 + R3 on controller opens/closes quick menu"),
                L("• Toque numa opção para ver e escolher os valores (no controle: ◀ ▶ trocam direto)",
                  "• Tap a setting to see and pick its values (on a controller: ◀ ▶ change it at once)"),
                L("• 'Menu completo' abre todas as configurações (abas no topo)",
                  "• 'Full menu' opens all settings (tabs at top)"),
                "",
                L("Desempenho:", "Performance:"),
                L("• Use FSR 1 + Nitidez Média para melhor equilíbrio FPS/qualidade",
                  "• Use FSR 1 + Medium Sharpening for best FPS/quality balance"),
                L("• Texturas 'Alta' é estável; 'Máxima' usa mais VRAM",
                  "• 'High' textures are stable; 'Maximum' uses more VRAM"),
                L("• Sombras distantes 'Ligado' ganha FPS mas pode piscar",
                  "• Far shadows 'On' gains FPS but may flicker"),
            };
            for (const char* line : help_lines) {
                if (strlen(line) == 0) {
                    content_y += 10.0f * u;
                    continue;
                }
                const ImVec2 ts = MeasureText(text_px, line, content_w);
                PutText(d, text_px, ImVec2(help_x + 24.0f * u, content_y), Pal::Sand, line, content_w);
                content_y += ts.y + 6.0f * u;
            }
            const float btn_h = 48.0f * u;
            const float btn_w = help_w * 0.7f;
            const float btn_x = help_x + (help_w - btn_w) * 0.5f;
            const float btn_y = help_y + help_h - btn_h - 20.0f * u;
            const ImVec2 ba(btn_x, btn_y), bb(btn_x + btn_w, btn_y + btn_h);
            d->AddRectFilled(ba, bb, IM_COL32(36, 41, 46, 255), 10.0f * u);
            d->AddRect(ba, bb, Pal::Gold, 10.0f * u, 0, 1.5f * u);
            const char* btn_text = L("Abrir GitHub do Porte", "Open Port GitHub");
            const ImVec2 bts = MeasureText(18.0f * u, btn_text);
            PutText(d, 18.0f * u, ImVec2(ba.x + (btn_w - bts.x) * 0.5f, ba.y + (btn_h - bts.y) * 0.5f),
                    Pal::GoldBright, btn_text);
        } else {
            // The panel: full height, a gold line on its right edge.
            d->AddRectFilled(pa, pb, IM_COL32(22, 25, 29, 246));
            d->AddLine(ImVec2(pb.x, pa.y), ImVec2(pb.x, pb.y), Pal::GoldDeep, 1.5f * u);
            const float pad = 36.0f * u;
            // The top line: how to close it (as Daedalus's "swipe left or press A to go back").
            PutText(d, 24.0f * u, ImVec2(pa.x + pad, pa.y + 22.0f * u), Pal::SandDim,
                    L("L3 + R3 abre e fecha · toque fora fecha", "L3 + R3 opens and closes · a tap outside closes"));
            d->PushClipRect(ImVec2(pa.x, pa.y + view_top), ImVec2(pb.x, pa.y + view_bottom), true);
            for (const DrawerItem& it : items) {
                const float y = panel_y + it.y - drawer.scroll;
                if (y + it.h < pa.y + view_top || y > pa.y + view_bottom) {
                    continue;
                }
                if (it.row < 0) {
                    // A section title: gold, uppercase, spaced.
                    const DrawerRow& first = drawer_rows[size_t(-1 - it.row)];
                    PutText(d, 28.0f * u, ImVec2(pa.x + pad, y + 14.0f * u), Pal::Gold, first.section.c_str());
                    continue;
                }
                const DrawerRow& row = drawer_rows[size_t(it.row)];
                const bool on = it.row == drawer.row;
                const ImVec2 ra(pa.x + 14.0f * u, y), rb(pb.x - 14.0f * u, y + it.h);
                if (on) {
                    d->AddRectFilled(ra, rb, Pal::PanelSel, 10.0f * u);
                    d->AddRectFilled(ra, ImVec2(ra.x + 4.0f * u, rb.y), Pal::Gold, 2.0f * u);
                }
                DrawRowIcon(d, ImVec2(pa.x + pad + 18.0f * u, y + it.h * 0.5f), u * 1.35f, row,
                            on ? Pal::GoldBright : Pal::Gold);
                const float text_x = pa.x + pad + 66.0f * u;
                const float text_w = rb.x - text_x - 16.0f * u;
                std::string value;
                if (row.help || row.action) {
                    value = row.values.empty() ? std::string() : row.values[0];
                } else {
                    const int now = row.get();
                    value = (now >= 0 && now < int(row.values.size())) ? row.values[size_t(now)] : std::string("—");
                }
                const float name_px = 42.0f * u, value_px = 30.0f * u;
                const std::string name = Fit(name_px, row.label, text_w);
                const std::string val = Fit(value_px, value, text_w);
                const float block = MeasureText(name_px, "Ag").y + 2.0f * u + MeasureText(value_px, "Ag").y;
                const float ty0 = y + (it.h - block) * 0.5f;
                PutText(d, name_px, ImVec2(text_x, ty0), on ? Pal::GoldBright : Pal::Sand, name.c_str());
                PutText(d, value_px, ImVec2(text_x, ty0 + MeasureText(name_px, "Ag").y + 2.0f * u),
                        Pal::SandDim, val.c_str());
            }
            d->PopClipRect();
            // sotc: the scroll bar, when the rows do not fit.
            if (max_scroll > 0.0f) {
                const float track = view_bottom - view_top;
                const float bar = std::max(40.0f * u, track * track / (track + max_scroll));
                const float by = pa.y + view_top + (track - bar) * (drawer.scroll / max_scroll);
                d->AddRectFilled(ImVec2(pb.x - 8.0f * u, by), ImVec2(pb.x - 3.0f * u, by + bar), Pal::GoldDeep,
                                 3.0f * u);
            }
            // The footer: the port and its version, and the frame rate.
            static const std::string footer = [] {
                const char* v = std::getenv("SOTC_PORT_VERSION");
                return std::string("Shadow of the Colossus — Android v") + (v && *v ? v : "?");
            }();
            char fps[32];
            std::snprintf(fps, sizeof(fps), "%.0f FPS", frame_ms_avg > 0.0f ? 1000.0f / frame_ms_avg : 0.0f);
            const float fy = pb.y - l.footer_h + 10.0f * u;
            PutText(d, 22.0f * u, ImVec2(pa.x + pad, fy), Pal::SandDim, footer.c_str());
            const ImVec2 fs = MeasureText(22.0f * u, fps);
            PutText(d, 22.0f * u, ImVec2(pb.x - pad - fs.x, fy), Pal::Gold, fps);

            // The choice list of a row (as Daedalus's dialog): radio dots, "cancel" at the bottom.
            if (drawer_pick >= 0 && drawer_pick < int(drawer_rows.size())) {
                const DrawerRow& row = drawer_rows[size_t(drawer_pick)];
                const PickBox b = DrawerPickBox(W, H, u, row.values.size());
                const ImVec2 ba(o.x + b.x, o.y + b.y), bb(o.x + b.x + b.w, o.y + b.y + b.h);
                d->AddRectFilled(o, ImVec2(o.x + W, o.y + H), IM_COL32(0, 0, 0, 90));
                d->AddRectFilled(ba, bb, IM_COL32(40, 44, 50, 252), 14.0f * u);
                d->AddRect(ba, bb, Pal::GoldDeep, 14.0f * u, 0, 1.2f * u);
                PutText(d, 42.0f * u, ImVec2(ba.x + 34.0f * u, ba.y + 26.0f * u), Pal::GoldBright, row.label.c_str());
                const int now = row.get();
                for (size_t i = 0; i < row.values.size(); ++i) {
                    const float iy = ba.y + b.title_h + b.item_h * float(i);
                    const ImVec2 c(ba.x + 56.0f * u, iy + b.item_h * 0.5f);
                    const bool sel = int(i) == now;
                    d->AddCircle(c, 19.0f * u, sel ? Pal::Gold : Pal::SandDim, 0, 3.0f * u);
                    if (sel) {
                        d->AddCircleFilled(c, 10.0f * u, Pal::Gold);
                    }
                    const ImVec2 vs = MeasureText(38.0f * u, row.values[i].c_str());
                    PutText(d, 38.0f * u, ImVec2(ba.x + 100.0f * u, iy + (b.item_h - vs.y) * 0.5f),
                            sel ? Pal::GoldBright : Pal::Sand, row.values[i].c_str());
                }
                const char* cancel = L("Cancelar", "Cancel");
                const ImVec2 cs = MeasureText(34.0f * u, cancel);
                PutText(d, 34.0f * u, ImVec2(bb.x - 36.0f * u - cs.x, bb.y - b.cancel_h * 0.5f - cs.y * 0.5f), Pal::Gold,
                        cancel);
            }
        }
    } else {
        // The handle on the left edge: the way in.
        const float hx = o.x + 2.0f * u, hy = o.y + (H - l.handle_h) * 0.5f;
        const ImVec2 ha(hx, hy), hb(hx + l.handle_w, hy + l.handle_h);
        // sotc: very transparent, so it does not hide the game.
        d->AddRectFilled(ha, hb, IM_COL32(200, 164, 98, 45), 6.0f * u, ImDrawFlags_RoundCornersRight);
        for (int i = 0; i < 3; ++i) {
            const float ly = hy + l.handle_h * (0.3f + 0.2f * float(i));
            d->AddLine(ImVec2(hx + 6.0f * u, ly), ImVec2(hx + l.handle_w - 6.0f * u, ly), IM_COL32(240, 230, 210, 80),
                       2.5f * u);
        }
        const float cx = hx + l.handle_w - 10.0f * u;
        const float cy = hy + l.handle_h * 0.5f;
        const float as = 6.0f * u;
        d->AddTriangleFilled(ImVec2(cx - as, cy - as), ImVec2(cx - as, cy + as), ImVec2(cx, cy),
                             IM_COL32(240, 230, 210, 80));
    }
    ImGui::End();
}

// sotc: the drawer's pointer (a finger on the screen, the mouse on the PC), as a fraction of the
// window (0..1). The touch events come that way; the mouse is converted.
bool DrawerPointer(const SDL_Event& event, float& fx, float& fy) {
    switch (event.type) {
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED:
            fx = event.tfinger.x;
            fy = event.tfinger.y;
            return true;
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            const SDL_MouseID which = event.type == SDL_EVENT_MOUSE_MOTION ? event.motion.which : event.button.which;
            if (which == SDL_TOUCH_MOUSEID) {
                return false;  // a touch: the finger events already have it
            }
            const SDL_WindowID id =
                event.type == SDL_EVENT_MOUSE_MOTION ? event.motion.windowID : event.button.windowID;
            const float x = event.type == SDL_EVENT_MOUSE_MOTION ? event.motion.x : event.button.x;
            const float y = event.type == SDL_EVENT_MOUSE_MOTION ? event.motion.y : event.button.y;
            SDL_Window* window = SDL_GetWindowFromID(id);
            int w = 0, h = 0;
            if (!window || !SDL_GetWindowSizeInPixels(window, &w, &h) || w <= 0 || h <= 0) {
                return false;
            }
            const float density = PixelDensity(id);
            fx = x * density / float(w);
            fy = y * density / float(h);
            return true;
        }
        default:
            return false;
    }
}

// sotc: the drawer's gesture: a swipe from the left edge opens it (a tap on the handle too), a
// swipe to the left closes it. Returns true when the drawer took the event.
bool DrawerGesture(const SDL_Event& event) {
    const bool touch = event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION ||
                       event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED;
    const bool mouse = event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                       event.type == SDL_EVENT_MOUSE_BUTTON_UP;
    if (!touch && !mouse) {
        return false;
    }
    if (mouse) {
        if (event.type != SDL_EVENT_MOUSE_MOTION && event.button.button != SDL_BUTTON_LEFT) {
            return false;  // only the left button
        }
    }
    float fx = 0.0f, fy = 0.0f;
    if (!DrawerPointer(event, fx, fy)) {
        return false;
    }
    const bool open = drawer_open.load(std::memory_order_relaxed);
    constexpr float kHandleFrac = 0.04f;  // ~77px on 1920px: wider than the 32dp visual handle
    if (mouse && !open && !drawer.press) {
        // The drawer is closed and the mouse is not on the handle: the click is the game's (the PC
        // camera takes it and hides the cursor).
        if (event.type == SDL_EVENT_MOUSE_MOTION) {
            return false;
        }
        if (fx > kHandleFrac) {
            return false;
        }
    }
    const bool down = event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    const bool up = event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED ||
                    event.type == SDL_EVENT_MOUSE_BUTTON_UP;
    const bool motion = event.type == SDL_EVENT_FINGER_MOTION || event.type == SDL_EVENT_MOUSE_MOTION;
    if (down) {
        drawer.press = true;
        drawer.can_drag = fx < kHandleFrac || open;
        drawer.dragged = false;
        drawer.press_x = fx;
        drawer.press_y = fy;
        drawer.last_y = fy;
        drawer.scrolling = false;
    }
    drawer.x = fx;
    drawer.y = fy;
    if (motion && drawer.press) {
        const float dx = fx - drawer.press_x;
        const float dy = fy - drawer.press_y;
        // sotc: a vertical drag inside the open drawer scrolls its rows.
        if (open && !drawer.dragged && (drawer.scrolling || (std::fabs(dy) > 0.02f && std::fabs(dy) > std::fabs(dx)))) {
            drawer.scrolling = true;
            drawer.scroll_frac += drawer.last_y - fy;
            drawer.last_y = fy;
            return true;
        }
        if (drawer.can_drag && dx > 0.04f) {
            drawer.dragged = true;
            SetDrawerOpen(true);
        } else if (drawer.can_drag && dx < -0.04f) {
            drawer.dragged = true;
            SetDrawerOpen(false);
        }
    }
    if (up && drawer.press) {
        drawer.press = false;
        const float moved = std::fabs(fx - drawer.press_x) + std::fabs(fy - drawer.press_y);
        if (!drawer.dragged && !drawer.scrolling && moved < 0.03f) {
            drawer.tap = true;
            drawer.tap_x = fx;
            drawer.tap_y = fy;
        }
        drawer.dragged = false;
        drawer.scrolling = false;
    }
    return true;
}

// sotc: the controller in the drawer: the d-pad walks the rows, left and right change the value,
// A changes it too, B closes. Returns true when the drawer took the event.
bool DrawerPad(const SDL_Event& event) {
    switch (event.type) {
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
            const int count = int(drawer_rows.size());
            switch (event.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP:
                    drawer.row = count ? (drawer.row + count - 1) % count : 0;
                    return true;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
                    drawer.row = count ? (drawer.row + 1) % count : 0;
                    return true;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
                case SDL_GAMEPAD_BUTTON_SOUTH:
                    DrawerStep(event.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT ? -1 : 1);
                    return true;
                case SDL_GAMEPAD_BUTTON_EAST:
                    SetDrawerOpen(false);
                    return true;
                default:
                    return false;
            }
        }
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            return true;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
            if (event.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY) {
                return false;
            }
            const int count = int(drawer_rows.size());
            static bool was_down = false, was_up = false;
            const bool down = event.gaxis.value > 20000, up = event.gaxis.value < -20000;
            if (down && !was_down) {
                drawer.row = count ? (drawer.row + 1) % count : 0;
            }
            if (up && !was_up) {
                drawer.row = count ? (drawer.row + count - 1) % count : 0;
            }
            was_down = down;
            was_up = up;
            return true;
        }
        default:
            return false;
    }
}

// ---- sotc: the on-screen touch controls (as in phone games) ---------------------------------
// The PS4 pad drawn over the game: two sticks, the d-pad, the face buttons, the shoulders, L3/R3,
// Options and the touchpad. They hide while a physical controller is in use (connected and with
// input in the last 30 s) and come back when it leaves or the screen is touched. The drawer has the
// mode (auto / always / off) and the layout editor (drag, save, default). Under imgui_mutex (the
// window thread's events and the present thread's drawing); the pad state the runtime reads
// (bbgpu_touch_pad) is atomic.
namespace Touch {

enum : u32 {
    kL3 = 0x2, kR3 = 0x4, kOptions = 0x8, kUp = 0x10, kRight = 0x20, kDown = 0x40, kLeft = 0x80,
    kL2 = 0x100, kR2 = 0x200, kL1 = 0x400, kR1 = 0x800, kTriangle = 0x1000, kCircle = 0x2000,
    kCross = 0x4000, kSquare = 0x8000, kTouchpad = 0x100000,
};

enum class Kind { Button, LeftStick, RightStick, Dpad, Face };

struct Control {
    const char* id;
    Kind kind;
    u32 bits;
    const char* label;
    float def_x, def_y;  // the default center, as a fraction of the screen
    float r;             // the radius, as a fraction of the screen's height
    float x = 0.0f, y = 0.0f;
};

std::vector<Control> controls = {
    {"lstick", Kind::LeftStick, 0, "", 0.13f, 0.70f, 0.14f},
    {"rstick", Kind::RightStick, 0, "", 0.70f, 0.78f, 0.12f},
    {"dpad", Kind::Dpad, 0, "", 0.30f, 0.84f, 0.10f},
    {"face", Kind::Face, 0, "", 0.875f, 0.57f, 0.16f},
    {"l1", Kind::Button, kL1, "L1", 0.07f, 0.28f, 0.055f},
    {"l2", Kind::Button, kL2, "L2", 0.07f, 0.14f, 0.055f},
    {"r1", Kind::Button, kR1, "R1", 0.93f, 0.28f, 0.055f},
    {"r2", Kind::Button, kR2, "R2", 0.93f, 0.14f, 0.055f},
    {"l3", Kind::Button, kL3, "L3", 0.25f, 0.58f, 0.045f},
    {"r3", Kind::Button, kR3, "R3", 0.57f, 0.70f, 0.045f},
    {"touchpad", Kind::Button, kTouchpad, "TOUCH", 0.42f, 0.13f, 0.05f},
    {"options", Kind::Button, kOptions, "OPTIONS", 0.58f, 0.13f, 0.05f},
};

int mode = 0;  // 0 auto, 1 always, 2 off
bool loaded = false;
bool editing = false;
std::vector<std::pair<float, float>> edit_backup;
float view_w = 1920.0f, view_h = 1080.0f;  // the last drawn size (the aspect for the hit tests)

// The edit bar's buttons (save, default, cancel), as fractions of the screen; set when drawn.
struct Rect {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool In(float x, float y) const {
        return x >= x0 && x <= x1 && y >= y0 && y <= y1;
    }
};
Rect edit_buttons[3];

struct Finger {
    SDL_FingerID id = 0;
    int control = -1;
    float x = 0, y = 0;    // now, fraction
    float gx = 0, gy = 0;  // the grab offset (editing)
};
std::vector<Finger> fingers;

std::atomic<u32> out_buttons{0};
std::atomic<int> out_stick[4] = {-1, -1, -1, -1};
std::atomic<bool> pad_connected{false};
std::atomic<long long> last_pad_ms{0}, last_touch_ms{0};

long long NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::filesystem::path LayoutPath() {
    const auto settings = LauncherSettingsPath();
    return settings.empty() ? std::filesystem::path{} : settings.parent_path() / "touch_controls.txt";
}

void Load() {
    if (loaded) {
        return;
    }
    loaded = true;
    for (Control& c : controls) {
        c.x = c.def_x;
        c.y = c.def_y;
    }
    const auto path = LayoutPath();
    if (path.empty()) {
        return;
    }
    std::ifstream in(path);
    std::string key;
    while (in >> key) {
        if (key == "mode") {
            in >> mode;
            mode = std::clamp(mode, 0, 2);
            continue;
        }
        float x = 0, y = 0;
        if (!(in >> x >> y)) {
            break;
        }
        for (Control& c : controls) {
            if (key == c.id) {
                c.x = std::clamp(x, 0.0f, 1.0f);
                c.y = std::clamp(y, 0.0f, 1.0f);
            }
        }
    }
}

void Save() {
    const auto path = LayoutPath();
    if (path.empty()) {
        return;
    }
    std::ofstream out(path, std::ios::trunc);
    out << "mode " << mode << "\n";
    for (const Control& c : controls) {
        out << c.id << " " << c.x << " " << c.y << "\n";
    }
}

bool PhysicalActive() {
    if (!pad_connected.load(std::memory_order_relaxed)) {
        return false;
    }
    const long long pad = last_pad_ms.load(std::memory_order_relaxed);
    return pad > 0 && NowMs() - pad < 30000 && pad > last_touch_ms.load(std::memory_order_relaxed);
}

bool Shown() {
    Load();
    if (editing) {
        return true;
    }
    if (menu_open || drawer_open.load(std::memory_order_relaxed) || text_entry_active || list_active) {
        return false;
    }
    return mode == 1 || (mode == 0 && !PhysicalActive());
}

void Release() {
    fingers.clear();
    out_buttons.store(0, std::memory_order_relaxed);
    for (auto& s : out_stick) {
        s.store(-1, std::memory_order_relaxed);
    }
}

// The pad state from the fingers on the controls.
void Publish() {
    const float aspect = view_w / std::max(1.0f, view_h);
    u32 bits = 0;
    int stick[4] = {-1, -1, -1, -1};
    for (const Finger& f : fingers) {
        if (f.control < 0 || editing) {
            continue;
        }
        const Control& c = controls[size_t(f.control)];
        // The offset from the center in radii (x scaled by the aspect: r is a fraction of the height).
        float dx = (f.x - c.x) * aspect / c.r, dy = (f.y - c.y) / c.r;
        switch (c.kind) {
            case Kind::Button:
                bits |= c.bits;
                break;
            case Kind::LeftStick:
            case Kind::RightStick: {
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len > 1.0f) {
                    dx /= len;
                    dy /= len;
                }
                const int base = c.kind == Kind::LeftStick ? 0 : 2;
                stick[base] = std::clamp(int(128.0f + dx * 127.0f), 0, 255);
                stick[base + 1] = std::clamp(int(128.0f + dy * 127.0f), 0, 255);
                break;
            }
            case Kind::Dpad: {
                if (dx * dx + dy * dy < 0.2f * 0.2f) {
                    break;
                }
                const float a = std::atan2(dy, dx);  // 8 directions
                const int sector = int(std::lround(a / (3.14159265f / 4.0f)) + 8) % 8;
                static const u32 dirs[8] = {kRight, kRight | kDown, kDown, kDown | kLeft,
                                            kLeft,  kLeft | kUp,    kUp,   kUp | kRight};
                bits |= dirs[sector];
                break;
            }
            case Kind::Face:
                if (std::fabs(dx) > std::fabs(dy)) {
                    bits |= dx > 0 ? kCircle : kSquare;
                } else {
                    bits |= dy > 0 ? kCross : kTriangle;
                }
                break;
        }
    }
    out_buttons.store(bits, std::memory_order_relaxed);
    for (int i = 0; i < 4; ++i) {
        out_stick[i].store(stick[i], std::memory_order_relaxed);
    }
}

int HitControl(float fx, float fy) {
    const float aspect = view_w / std::max(1.0f, view_h);
    int best = -1;
    float best_d = 1e9f;
    for (size_t i = 0; i < controls.size(); ++i) {
        const Control& c = controls[i];
        const float dx = (fx - c.x) * aspect, dy = fy - c.y;
        const float d = std::sqrt(dx * dx + dy * dy) / c.r;
        if (d < 1.25f && d < best_d) {  // a little larger than drawn: easier to hit
            best_d = d;
            best = int(i);
        }
    }
    return best;
}

void EditEnd(int how) {  // 0 save, 1 default (keeps editing), 2 cancel
    if (how == 1) {
        for (Control& c : controls) {
            c.x = c.def_x;
            c.y = c.def_y;
        }
        return;
    }
    if (how == 2) {
        for (size_t i = 0; i < controls.size() && i < edit_backup.size(); ++i) {
            controls[i].x = edit_backup[i].first;
            controls[i].y = edit_backup[i].second;
        }
    } else {
        Save();
    }
    editing = false;
    Release();
    SotcEvent::Log("MENU", "%s",
                   how == 0 ? L("Posição dos controles salva", "Touch controls layout saved")
                            : L("Edição dos controles cancelada", "Touch controls edit cancelled"));
}

void EditBegin() {
    Load();
    edit_backup.clear();
    for (const Control& c : controls) {
        edit_backup.emplace_back(c.x, c.y);
    }
    Release();
    editing = true;
}

// The window thread's finger events. True when the controls took the event.
bool Event(const SDL_Event& event) {
    const bool down = event.type == SDL_EVENT_FINGER_DOWN;
    const bool motion = event.type == SDL_EVENT_FINGER_MOTION;
    const bool up = event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED;
    if (!down && !motion && !up) {
        return false;
    }
    const float fx = event.tfinger.x, fy = event.tfinger.y;
    const SDL_FingerID id = event.tfinger.fingerID;
    auto it = std::find_if(fingers.begin(), fingers.end(), [&](const Finger& f) { return f.id == id; });
    if (down) {
        last_touch_ms.store(NowMs(), std::memory_order_relaxed);  // a touch: the controls come back
        if (!Shown()) {
            return false;
        }
        if (editing) {
            for (int b = 0; b < 3; ++b) {
                if (edit_buttons[b].In(fx, fy)) {
                    EditEnd(b);
                    return true;
                }
            }
        }
        const int hit = HitControl(fx, fy);
        if (hit < 0) {
            return editing;  // while editing, the screen is the editor's
        }
        Finger f;
        f.id = id;
        f.control = hit;
        f.x = fx;
        f.y = fy;
        f.gx = controls[size_t(hit)].x - fx;
        f.gy = controls[size_t(hit)].y - fy;
        fingers.push_back(f);
        Publish();
        return true;
    }
    if (it == fingers.end()) {
        return editing;
    }
    if (motion) {
        it->x = fx;
        it->y = fy;
        if (editing && it->control >= 0) {
            Control& c = controls[size_t(it->control)];
            c.x = std::clamp(fx + it->gx, 0.02f, 0.98f);
            c.y = std::clamp(fy + it->gy, 0.04f, 0.98f);
        }
    } else {
        fingers.erase(it);
    }
    Publish();
    return true;
}

void DrawFaceSymbol(ImDrawList* d, int which, ImVec2 c, float s, ImU32 col, float th) {
    switch (which) {
        case 0:  // triangle
            d->AddTriangle(ImVec2(c.x, c.y - s), ImVec2(c.x - s * 0.95f, c.y + s * 0.65f),
                           ImVec2(c.x + s * 0.95f, c.y + s * 0.65f), col, th);
            break;
        case 1:  // circle
            d->AddCircle(c, s, col, 0, th);
            break;
        case 2:  // cross
            d->AddLine(ImVec2(c.x - s * 0.8f, c.y - s * 0.8f), ImVec2(c.x + s * 0.8f, c.y + s * 0.8f), col, th);
            d->AddLine(ImVec2(c.x + s * 0.8f, c.y - s * 0.8f), ImVec2(c.x - s * 0.8f, c.y + s * 0.8f), col, th);
            break;
        default:  // square
            d->AddRect(ImVec2(c.x - s * 0.8f, c.y - s * 0.8f), ImVec2(c.x + s * 0.8f, c.y + s * 0.8f), col, 0.0f, 0,
                       th);
            break;
    }
}

// The present thread: the controls over the game.
void Draw() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->WorkPos;
    const float W = vp->WorkSize.x, H = vp->WorkSize.y;
    view_w = W;
    view_h = H;
    if (!Shown()) {
        if (!fingers.empty()) {
            Release();
        }
        return;
    }
    const float u = std::max(0.5f, std::min(W / 1920.0f, H / 1080.0f));
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const u32 held = out_buttons.load(std::memory_order_relaxed);
    const ImU32 fill = IM_COL32(255, 255, 255, editing ? 60 : 34), fill_on = IM_COL32(255, 255, 255, 110);
    const ImU32 line = IM_COL32(255, 255, 255, editing ? 200 : 105), text = IM_COL32(255, 255, 255, 170);
    const float th = 2.0f * u;
    if (editing) {
        d->AddRectFilled(o, ImVec2(o.x + W, o.y + H), IM_COL32(0, 0, 0, 90));
    }
    for (size_t i = 0; i < controls.size(); ++i) {
        const Control& c = controls[i];
        const ImVec2 p(o.x + c.x * W, o.y + c.y * H);
        const float r = c.r * H;
        const Finger* finger = nullptr;
        for (const Finger& f : fingers) {
            if (f.control == int(i)) {
                finger = &f;
            }
        }
        switch (c.kind) {
            case Kind::Button: {
                const bool on = (held & c.bits) != 0;
                d->AddCircleFilled(p, r, on ? fill_on : fill);
                d->AddCircle(p, r, line, 0, th);
                const float px = (std::strlen(c.label) > 3 ? 13.0f : 22.0f) * u;
                const ImVec2 ts = MeasureText(px, c.label);
                PutText(d, px, ImVec2(p.x - ts.x * 0.5f, p.y - ts.y * 0.5f), text, c.label);
                break;
            }
            case Kind::LeftStick:
            case Kind::RightStick: {
                d->AddCircleFilled(p, r, fill);
                d->AddCircle(p, r, line, 0, th);
                ImVec2 k = p;
                if (finger && !editing) {
                    float dx = finger->x * W + o.x - p.x, dy = finger->y * H + o.y - p.y;
                    const float len = std::sqrt(dx * dx + dy * dy);
                    if (len > r) {
                        dx *= r / len;
                        dy *= r / len;
                    }
                    k = ImVec2(p.x + dx, p.y + dy);
                }
                d->AddCircleFilled(k, r * 0.42f, finger ? fill_on : IM_COL32(255, 255, 255, 70));
                d->AddCircle(k, r * 0.42f, line, 0, th);
                break;
            }
            case Kind::Dpad: {
                const float a = r * 0.36f;
                struct Arm {
                    u32 bit;
                    float dx, dy;
                } arms[4] = {{kUp, 0, -1}, {kDown, 0, 1}, {kLeft, -1, 0}, {kRight, 1, 0}};
                for (const Arm& arm : arms) {
                    const ImVec2 cc(p.x + arm.dx * r * 0.62f, p.y + arm.dy * r * 0.62f);
                    const ImVec2 aa(cc.x - a, cc.y - a), bb(cc.x + a, cc.y + a);
                    d->AddRectFilled(aa, bb, (held & arm.bit) ? fill_on : fill, 4.0f * u);
                    d->AddRect(aa, bb, line, 4.0f * u, 0, th);
                    // The arrow.
                    const float s = a * 0.45f;
                    const ImVec2 tip(cc.x + arm.dx * s, cc.y + arm.dy * s);
                    const ImVec2 b1(cc.x - arm.dx * s + arm.dy * s, cc.y - arm.dy * s + arm.dx * s);
                    const ImVec2 b2(cc.x - arm.dx * s - arm.dy * s, cc.y - arm.dy * s - arm.dx * s);
                    d->AddTriangleFilled(tip, b1, b2, text);
                }
                break;
            }
            case Kind::Face: {
                struct Btn {
                    u32 bit;
                    float dx, dy;
                    int sym;
                    ImU32 col;
                } btns[4] = {{kTriangle, 0, -1, 0, IM_COL32(90, 220, 170, 200)},
                             {kCircle, 1, 0, 1, IM_COL32(255, 105, 110, 200)},
                             {kCross, 0, 1, 2, IM_COL32(120, 170, 255, 200)},
                             {kSquare, -1, 0, 3, IM_COL32(240, 140, 220, 200)}};
                const float br = r * 0.34f;
                for (const Btn& b : btns) {
                    const ImVec2 bc(p.x + b.dx * r * 0.62f, p.y + b.dy * r * 0.62f);
                    d->AddCircleFilled(bc, br, (held & b.bit) ? fill_on : fill);
                    d->AddCircle(bc, br, line, 0, th);
                    DrawFaceSymbol(d, b.sym, bc, br * 0.5f, b.col, 2.5f * u);
                }
                break;
            }
        }
        if (editing) {
            d->AddCircle(p, r * 1.08f, finger ? IM_COL32(255, 210, 90, 255) : IM_COL32(255, 210, 90, 140), 0,
                         2.0f * u);
        }
    }
    if (editing) {
        // The edit bar: the hint and the three buttons.
        const char* hint =
            L("Arraste os controles para a posição desejada", "Drag the controls where you want them");
        const ImVec2 hs = MeasureText(20.0f * u, hint);
        PutText(d, 20.0f * u, ImVec2(o.x + (W - hs.x) * 0.5f, o.y + H * 0.30f), IM_COL32(255, 230, 170, 255),
                hint);
        const char* labels[3] = {L("Salvar", "Save"), L("Padrão", "Default"), L("Cancelar", "Cancel")};
        const float bw = 190.0f * u, bh = 64.0f * u, gap = 24.0f * u;
        const float total = bw * 3 + gap * 2;
        const float by = o.y + H * 0.36f;
        for (int b = 0; b < 3; ++b) {
            const float bx = o.x + (W - total) * 0.5f + float(b) * (bw + gap);
            d->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh),
                             b == 0 ? IM_COL32(200, 164, 98, 230) : IM_COL32(40, 36, 30, 230), 6.0f * u);
            d->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), IM_COL32(200, 164, 98, 255), 6.0f * u, 0,
                       2.0f * u);
            const ImVec2 ts = MeasureText(22.0f * u, labels[b]);
            PutText(d, 22.0f * u, ImVec2(bx + (bw - ts.x) * 0.5f, by + (bh - ts.y) * 0.5f),
                    b == 0 ? IM_COL32(28, 24, 18, 255) : IM_COL32(240, 225, 190, 255), labels[b]);
            edit_buttons[b] = {(bx - o.x) / W, (by - o.y) / H, (bx + bw - o.x) / W, (by + bh - o.y) / H};
        }
    }
}

}  // namespace Touch

int TouchModeGet() {
    Touch::Load();
    return Touch::mode;
}

void TouchModeSet(int value) {
    Touch::Load();
    Touch::mode = std::clamp(value, 0, 2);
    Touch::Save();
}

void TouchEditBegin() {
    SetDrawerOpen(false);
    Touch::EditBegin();
}

}  // namespace

void Init(const Vulkan::Instance& instance, vk::Format format, u32 image_count) {
    s_instance = &instance;
    std::scoped_lock lock{imgui_mutex};
    if (initialized) {
        return;
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // window positions are not kept
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.BackendPlatformName = "bbport";

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg].w = 0.92f;

    ImFontConfig font_config;
    font_config.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(bb_font_ttf), int(bb_font_ttf_end - bb_font_ttf), 18.0f,
                                   &font_config);

    const vk::Instance vk_instance = instance.GetInstance();
    ImGui_ImplVulkan_LoadFunctions(
        instance.ApiVersion(),
        [](const char* name, void* user) {
            return VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(*static_cast<const vk::Instance*>(user), name);
        },
        const_cast<vk::Instance*>(&vk_instance));

    const VkFormat color_format = static_cast<VkFormat>(format);
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = instance.ApiVersion();
    info.Instance = vk_instance;
    info.PhysicalDevice = instance.GetPhysicalDevice();
    info.Device = instance.GetDevice();
    info.QueueFamily = instance.GetGraphicsQueueFamilyIndex();
    info.Queue = instance.GetGraphicsQueue();
    info.DescriptorPoolSize = 16;
    info.MinImageCount = std::max(image_count, 2u);
    info.ImageCount = std::max(image_count, 2u);
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &color_format,
    };
    if (!ImGui_ImplVulkan_Init(&info)) {
        std::printf("Overlay: ImGui Vulkan backend init failed\n");
        ImGui::DestroyContext();
        return;
    }
    initialized = true;
    (void)StartRaw("fps_mode");  // sotc: the launcher's settings as the game starts (restart band)
    std::printf("Overlay: ready — L3+R3 opens quick drawer (Insert: full menu)\n");
}

void UpdateTextInput(SDL_Window* window) {
    // sotc: the menu's fullscreen choice, switched here on the window thread without the lock.
    if (const int fullscreen = pending_fullscreen.exchange(-1, std::memory_order_relaxed);
        fullscreen >= 0 && g_window) {
        g_window->SetFullscreen(fullscreen != 0);
    }
    bool want = false;
    {
        std::scoped_lock lock{imgui_mutex};
        want = initialized && menu_open && ImGui::GetIO().WantTextInput;
    }
    if (want != SDL_TextInputActive(window)) {
        if (want) {
            SDL_StartTextInput(window);
        } else {
            SDL_StopTextInput(window);
        }
    }
}

bool HandleEvent(const SDL_Event& event) {
    std::scoped_lock lock{imgui_mutex};
    if (!initialized) {
        return false;
    }
    ImGuiIO& io = ImGui::GetIO();
    // sotc: F7 switches 30 -> 60 -> unlimited FPS, as the menu's FPS choice (kept for the launcher).
    // The new state is shown at the next frame (Render).
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F7 && !event.key.repeat) {
        SetFpsMode((FpsMode() + 1) % 3);
        return true;
    }
    // sotc: F6 switches uncapped flip pacing: the game's own rate or the vblank grid
    // (sotc_fps_cap.h, videoout driver.cpp).
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F6 && !event.key.repeat) {
        const bool paced = SotcFpsCap::TogglePacer();
        SotcEvent::Log("KEY", "%s",
                       paced ? SotcUi::T("F6: ritmo dos quadros suave", "F6: smooth frame pacing")
                             : SotcUi::T("F6: quadros na grade do vblank", "F6: flips on the vblank grid"));
        return true;
    }
    // sotc: F8 switches the frame generation mode (off, DLSS-G, FSR 3; vk_framegen.h).
    // The new mode is shown at the next frame (Render).
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F8 && !event.key.repeat) {
        const Vulkan::FrameGen::Mode mode = Vulkan::FrameGen::Cycle();
        const char* fg_event_names[] = {SotcUi::T("desligada", "off"), "NVIDIA DLSS-G", "AMD FSR 3"};
        SotcEvent::Log("KEY", SotcUi::T("F8: geração de quadros %s", "F8: frame generation %s"),
                       fg_event_names[static_cast<int>(mode)]);
        if (mode == Vulkan::FrameGen::Mode::Off && !Vulkan::FrameGen::Available(Vulkan::FrameGen::Mode::Fsr) &&
            !Vulkan::FrameGen::Available(Vulkan::FrameGen::Mode::Dlss)) {
            toast_text = SotcUi::T("Geração de quadros: indisponível nesta placa",
                                   "Frame generation: not available on this GPU");
            toast_until_ms.store(NowMs() + 2500, std::memory_order_relaxed);
        }
        return true;
    }
    // sotc: F5 (diagnostic) saves the textures of the next frame (sotc_stats.h).
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F5 && !event.key.repeat) {
        SotcStats::tex_capture.store(true, std::memory_order_relaxed);
        SotcEvent::Log("KEY", "%s", SotcUi::T("F5: captura de texturas", "F5: texture capture"));
        toast_text = SotcUi::T("F5: texturas capturadas", "F5: textures captured");
        toast_until_ms.store(NowMs() + 2500, std::memory_order_relaxed);
        return true;
    }
    // sotc: F9 (diagnostic) uploads every cached texture again from guest memory (sotc_stats.h).
    // With the launcher's DLSS comparison on (SOTC_DLSS_COMPARE=1), F9 switches DLSS / FSR 1
    // instead (window.cpp).
    static const bool dlss_compare = [] {
        const char* v = std::getenv("SOTC_DLSS_COMPARE");
        return v && v[0] == '1';
    }();
    if (!dlss_compare && event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F9 && !event.key.repeat) {
        SotcStats::reload_all.store(true, std::memory_order_relaxed);
        SotcEvent::Log("KEY", "%s", SotcUi::T("F9: recarregar texturas", "F9: reload textures"));
        toast_text = SotcUi::T("F9: texturas recarregadas", "F9: textures reloaded");
        toast_until_ms.store(NowMs() + 2500, std::memory_order_relaxed);
        return true;
    }
    // sotc: F10 shows or hides the performance overlay.
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F10 && !event.key.repeat) {
        const bool on = !OverlayOn();
        BbSettings::Get().show_fps = false;  // the ini setting only gives the initial state
        overlay_on.store(on, std::memory_order_relaxed);
        SotcEvent::Log("KEY", "%s",
                       on ? SotcUi::T("F10: painel de desempenho mostrado", "F10: performance overlay shown")
                          : SotcUi::T("F10: painel de desempenho escondido", "F10: performance overlay hidden"));
        return true;
    }
    if (list_active && !menu_open && list_result == -1) {
        const int count = static_cast<int>(list_items.size());
        const auto move = [&](int delta) {
            list_confirm = -1;
            if (count) {
                list_selected = (list_selected + delta + count) % count;
                list_scroll = true;
            }
        };
        switch (event.type) {
            case SDL_EVENT_KEY_DOWN:
                switch (event.key.key) {
                    case SDLK_UP:
                    case SDLK_W:
                        move(-1);
                        break;
                    case SDLK_DOWN:
                    case SDLK_S:
                        move(1);
                        break;
                    case SDLK_RETURN:
                    case SDLK_KP_ENTER:
                    case SDLK_SPACE:
                        if (!event.key.repeat && list_confirm >= 0) {
                            list_result = -100 - list_confirm;  // delete it (PollSaveList)
                            list_confirm = -1;
                        } else if (!event.key.repeat && count) {
                            list_result = list_selected;
                        }
                        break;
                    case SDLK_ESCAPE:
                    case SDLK_BACKSPACE:
                        if (!event.key.repeat) {
                            if (list_confirm >= 0) {
                                list_confirm = -1;
                            } else {
                                list_result = -2;
                            }
                        }
                        break;
                    case SDLK_DELETE:
                        if (!event.key.repeat && list_selected >= list_first_deletable && list_selected < count) {
                            list_confirm = list_selected;
                        }
                        break;
                    default:
                        break;
                }
                return true;
            case SDL_EVENT_KEY_UP:
            case SDL_EVENT_TEXT_INPUT:
                return true;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                switch (event.gbutton.button) {
                    case SDL_GAMEPAD_BUTTON_DPAD_UP:
                        move(-1);
                        break;
                    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
                        move(1);
                        break;
                    case SDL_GAMEPAD_BUTTON_SOUTH:
                        if (list_confirm >= 0) {
                            list_result = -100 - list_confirm;
                            list_confirm = -1;
                        } else if (count) {
                            list_result = list_selected;
                        }
                        break;
                    case SDL_GAMEPAD_BUTTON_EAST:
                        if (list_confirm >= 0) {
                            list_confirm = -1;
                        } else {
                            list_result = -2;
                        }
                        break;
                    case SDL_GAMEPAD_BUTTON_NORTH:
                        if (list_selected >= list_first_deletable && list_selected < count) {
                            list_confirm = list_selected;
                        }
                        break;
                    default:
                        break;
                }
                return true;
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                return true;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                    const bool down = event.gaxis.value > 20000, up = event.gaxis.value < -20000;
                    if (down && !list_stick_down) {
                        move(1);
                    }
                    if (up && !list_stick_up) {
                        move(-1);
                    }
                    list_stick_down = down;
                    list_stick_up = up;
                }
                return true;
            case SDL_EVENT_MOUSE_MOTION: {
                const float density = PixelDensity(event.motion.windowID);
                io.AddMousePosEvent(event.motion.x * density, event.motion.y * density);
                return true;
            }
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (event.button.button == SDL_BUTTON_LEFT) {
                    io.AddMouseButtonEvent(0, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
                }
                return true;
            case SDL_EVENT_MOUSE_WHEEL:
                io.AddMouseWheelEvent(event.wheel.x, event.wheel.y);
                return true;
            default:
                break;
        }
    }
    // sotc: the quick drawer (the side menu, as the Eden emulator's): the swipe from the left
    // edge, the handle on the edge and the tap on a row. It is not open with the full menu.
    // sotc: the on-screen touch controls take the fingers on them first (the rest is the drawer's).
    if (!menu_open.load(std::memory_order_relaxed) && !drawer_open.load(std::memory_order_relaxed) &&
        Touch::Event(event)) {
        return true;
    }
    if (DrawerEnabled() && !menu_open.load(std::memory_order_relaxed) && DrawerGesture(event)) {
        return true;
    }
    const bool is_open = menu_open;
    const bool drawer_is_open = drawer_open.load(std::memory_order_relaxed);
    switch (event.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            const bool down = event.type == SDL_EVENT_KEY_DOWN;
            const bool toggle_key = (event.key.key == SDLK_INSERT || event.key.key == SDLK_F1);
            if (down && !event.key.repeat && MenuAllowed() &&
                (toggle_key || (is_open && event.key.key == SDLK_ESCAPE))) {
                SetOpen(toggle_key ? !is_open : false);
                return true;
            }
            if (!is_open) {
                return false;
            }
            return MenuEvent(event);  // sotc: the menu's own navigation (DrawMenu)
        }
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP: {
            const bool down = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
            const u8 button = event.gbutton.button;
            // sotc: L3 + R3 combo is now detected from the polled gamepad state in runtime_pad.c
            // (sample_host), which calls bbgpu_toggle_drawer(). This is authoritative and works
            // even when the drawer is open. The event-based detection was removed to avoid
            // double-firing and because SDL gamepad events are unreliable on Android.
            if (drawer_is_open) {
                return DrawerPad(event);
            }
            if (!is_open) {
                return false;
            }
            return MenuEvent(event);
        }
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (drawer_is_open) {
                return DrawerPad(event);
            }
            return is_open && MenuEvent(event);
        case SDL_EVENT_TEXT_INPUT: {
            // Typed characters (Ctrl+click on a slider, a text field): key events alone erase but
            // do not type. SDL sends them while text input is on (UpdateTextInput).
            if (!is_open) {
                return false;
            }
            io.AddInputCharactersUTF8(event.text.text);
            return true;
        }
        case SDL_EVENT_MOUSE_MOTION: {
            if (!is_open) {
                return false;
            }
            const float density = PixelDensity(event.motion.windowID);
            io.AddMousePosEvent(event.motion.x * density, event.motion.y * density);
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (!is_open) {
                return false;
            }
            const int button = event.button.button == SDL_BUTTON_LEFT     ? 0
                               : event.button.button == SDL_BUTTON_RIGHT  ? 1
                               : event.button.button == SDL_BUTTON_MIDDLE ? 2
                                                                          : -1;
            if (button >= 0) {
                io.AddMouseButtonEvent(button, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            }
            return true;
        }
        case SDL_EVENT_MOUSE_WHEEL:
            if (!is_open) {
                return false;
            }
            io.AddMouseWheelEvent(event.wheel.x, event.wheel.y);
            return true;
        default:
            return false;
    }
}

bool LoadingShown() {
    // sotc: a second without a game flip. Read from the presenter and the video out threads: the
    // races only move the moment by a frame.
    static std::atomic<u64> seen{~u64{0}};
    const u64 flips = SotcStats::flip_count.load(std::memory_order_relaxed);
    const long long now = NowMs();
    if (seen.exchange(flips, std::memory_order_relaxed) != flips) {
        last_flip_ms.store(now, std::memory_order_relaxed);
        return false;
    }
    return now - last_flip_ms.load(std::memory_order_relaxed) >= 1000;
}

// sotc: a SOTC_MENU_TRIGGER / SOTC_SET_TRIGGER file waits (scripted tests): Render handles it.
bool TriggerPending() {
    static const char* menu = std::getenv("SOTC_MENU_TRIGGER");
    static const char* set = std::getenv("SOTC_SET_TRIGGER");
    std::error_code ec;
    return (menu && std::filesystem::exists(menu, ec)) || (set && std::filesystem::exists(set, ec));
}

bool Visible() {
    return initialized &&
           (menu_open || text_entry_active || list_active || OverlayOn() || PerfBarOn() || ToastShown() ||
            LoadingShown() || TriggerPending() || upscaler_label.load(std::memory_order_relaxed) ||
            DrawerEnabled() ||  // sotc: the drawer's handle is always on the edge of the screen
            Touch::mode != 2 || Touch::editing);  // sotc: the on-screen controls
}

void SetUpscalerLabel(const char* label) {
    upscaler_label.store(label, std::memory_order_relaxed);
}

bool CapturesInput() {
    // sotc: the drawer holds the input too: the character does not walk while it is open.
    return menu_open || text_entry_active || list_active || Touch::editing ||
           (DrawerEnabled() && drawer_open.load(std::memory_order_relaxed));
}

// sotc: toggle the quick drawer (the side menu). Called from the runtime's polled gamepad state
// (runtime_pad.c) when L3 + R3 are pressed together (rising edge).
void ToggleDrawer() {
    std::scoped_lock lock{imgui_mutex};
    if (!initialized) {
        return;
    }
    const bool now = !drawer_open.load(std::memory_order_relaxed);
    SetDrawerOpen(now);
    std::fprintf(stderr, "SOTC quick drawer %s\n", now ? "opened" : "closed");
}

bool OpenSaveList(const std::string& title, const std::vector<std::string>& items, int focus, int first_deletable) {
    std::scoped_lock lock{imgui_mutex};
    if (!initialized) {
        return false;  // nothing could show it
    }
    list_title = title;
    list_items = items;
    list_icons = std::move(pending_icons);  // sotc: the pictures sent just before (or none)
    pending_icons.clear();
    list_selected = items.empty() ? 0 : std::clamp(focus, 0, static_cast<int>(items.size()) - 1);
    list_result = -1;
    list_confirm = -1;
    list_first_deletable = first_deletable < 0 ? static_cast<int>(items.size()) : first_deletable;
    list_scroll = true;
    list_active = true;
    ImGui::GetIO().MouseDrawCursor = true;
    return true;
}

void SetSaveListIcons(std::vector<std::string> paths) {
    std::scoped_lock lock{imgui_mutex};
    pending_icons = std::move(paths);
}

int PollSaveList() {
    std::scoped_lock lock{imgui_mutex};
    if (!list_active || list_result == -1) {
        return -1;
    }
    list_active = false;
    if (initialized) {
        ImGui::GetIO().MouseDrawCursor = menu_open.load();
    }
    return list_result;
}

void CloseSaveList() {
    std::scoped_lock lock{imgui_mutex};
    list_active = false;
    if (initialized) {
        ImGui::GetIO().MouseDrawCursor = menu_open.load();
    }
}

void SetTextEntry(bool active, const std::string& prompt, const std::string& text) {
    std::scoped_lock lock{imgui_mutex};
    text_entry_active = active;
    text_entry_prompt = prompt;
    text_entry_text = text;
}

void Render(vk::CommandBuffer cmdbuf, vk::ImageView view, vk::Extent2D extent, bool game_frame) {
    // Present interval for the FPS readout (measured also while nothing is drawn), game frames
    // only: a generated frame (FSR 3) is drawn half a frame later.
    const auto now = std::chrono::steady_clock::now();
    static auto last_draw = now;
    const float draw_ms = std::chrono::duration<float, std::milli>(now - last_draw).count();
    last_draw = now;
    if (game_frame) {
        const float ms = std::chrono::duration<float, std::milli>(now - last_present).count();
        last_present = now;
        if (ms > 0.0f && ms < 1000.0f) {
            frame_ms_avg = frame_ms_avg == 0.0f ? ms : frame_ms_avg * 0.95f + ms * 0.05f;
        }
        // sotc: the on-screen FPS counter in the log: each second, the lowest and the last value
        // it showed ("SOTC SCREEN FPS"), so the log has what the player sees (the 5 s averages of
        // "SOTC FPS" hide a 1 s dip to 32).
        if (frame_ms_avg > 0.0f) {
            static const auto start = now;
            static auto second_start = now;
            static float lowest = 1e9f;
            const float shown = 1000.0f / frame_ms_avg;
            lowest = std::min(lowest, shown);
            if (now - second_start >= std::chrono::seconds(1)) {
                std::fprintf(stderr, "SOTC SCREEN FPS %.0fs: lowest %.0f, now %.0f\n",
                             std::chrono::duration<float>(now - start).count(), lowest, shown);
                second_start = now;
                lowest = 1e9f;
            }
        }
        if (ms > 0.0f && ms < 5000.0f) {
            RecordFrame(ms);
        }
    }
    const float ms = draw_ms;
    // The frame generation mode changed (F8): shown for 2.5 s.
    static Vulkan::FrameGen::Mode shown_mode = Vulkan::FrameGen::Current();
    if (const Vulkan::FrameGen::Mode mode = Vulkan::FrameGen::Current(); mode != shown_mode) {
        shown_mode = mode;
        std::scoped_lock lock{imgui_mutex};
        toast_text =
            std::string(SotcUi::T("Geração de quadros: ", "Frame generation: ")) + Vulkan::FrameGen::Name(mode);
        toast_until_ms.store(NowMs() + 2500, std::memory_order_relaxed);
    }
    // The flip pacing was switched (F6).
    static bool shown_paced = SotcFpsCap::flip_pacer;
    if (const bool paced = SotcFpsCap::flip_pacer; paced != shown_paced) {
        shown_paced = paced;
        std::scoped_lock lock{imgui_mutex};
        toast_text =
            paced ? SotcUi::T("Ritmo dos quadros: suave (ritmo do jogo)", "Frame pacing: smooth (game's rate)")
                  : SotcUi::T("Ritmo dos quadros: grade do vblank (original)", "Frame pacing: vblank grid (original)");
        toast_until_ms.store(NowMs() + 2500, std::memory_order_relaxed);
    }
    // The FPS mode was switched (F7 or the menu).
    static int shown_fps_mode = FpsMode();
    if (const int fps_mode = FpsMode(); fps_mode != shown_fps_mode) {
        shown_fps_mode = fps_mode;
        std::scoped_lock lock{imgui_mutex};
        toast_text = FpsModeName(fps_mode);
        toast_until_ms.store(NowMs() + 2500, std::memory_order_relaxed);
    }
    if (report_in.load(std::memory_order_relaxed) > 0 && report_in.fetch_sub(1, std::memory_order_relaxed) == 1) {
        AskForReport();
    }
    if (!Visible()) {
        return;
    }
    std::scoped_lock lock{imgui_mutex};
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(float(extent.width), float(extent.height));
    io.DeltaTime = ms > 0.0f && ms < 1000.0f ? ms / 1000.0f : 1.0f / 60.0f;
    // UI scale follows the display height (1080p = 1).
    const float scale = std::max(float(extent.height) / 1080.0f, 0.75f);
    if (std::abs(scale - base_scale) > 0.01f) {
        ImGuiStyle& style = ImGui::GetStyle();
        style.ScaleAllSizes(scale / base_scale);
        style.FontScaleMain = scale;
        base_scale = scale;
    }

    EnsureCjkFont();  // sotc: Chinese / Korean glyphs, before the frame (fonts change between frames)
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    const bool loading = LoadingShown() && !list_active && !text_entry_active;
    static bool was_loading = false;
    static long long loading_since = 0;
    if (loading != was_loading) {  // sotc: one log line when it appears and when it goes away
        was_loading = loading;
        if (loading) {
            loading_since = NowMs();
            std::fprintf(stderr, "SOTC loading screen: shown\n");
            SotcEvent::Log("GAME", "%s",
                           SotcUi::T("Tela de carregamento (o jogo parou de mostrar quadros)",
                                     "Loading screen (the game stopped showing frames)"));
        } else {
            std::fprintf(stderr, "SOTC loading screen: hidden after %.1f s\n",
                         double(NowMs() - loading_since) / 1000.0);
            SotcEvent::Log("GAME", SotcUi::T("Fim da tela de carregamento (%.1f s)", "Loading screen over (%.1f s)"),
                           double(NowMs() - loading_since) / 1000.0);
        }
    }
    if (loading) {
        LoadingScreen();
    }
    // sotc: SOTC_MENU_TRIGGER=<file>: when the file appears it is removed and the menu opens or
    // closes (scripted pictures of the menu: the "menu" event of tools/sotc_play.py).
    static const char* menu_trigger = std::getenv("SOTC_MENU_TRIGGER");
    if (menu_trigger && MenuAllowed() && std::remove(menu_trigger) == 0) {
        SetOpen(!menu_open);
    }
    // sotc: SOTC_SET_TRIGGER=<file>: "tex=off|high|max", "fps=30|60|unlimited",
    // "up=fsr1|bilinear" or "rcas=high|medium|low|off" in the file sets that quick setting as the
    // menu does, then the file is removed (scripted tests: tools/sotc_play.py).
    static const char* set_trigger = std::getenv("SOTC_SET_TRIGGER");
    if (set_trigger) {
        if (std::FILE* f = std::fopen(set_trigger, "rb")) {
            char line[32] = {};
            std::fread(line, 1, sizeof(line) - 1, f);
            std::fclose(f);
            std::remove(set_trigger);
            const std::string text{line};
            const std::string key = text.substr(0, text.find('='));
            const char v = text.size() > key.size() + 1 ? text[key.size() + 1] : 0;
            if (key == "tex") {
                SetTextureLevel(v == 'o' ? 0 : v == 'm' ? 2 : 1);
            } else if (key == "fps") {
                SetFpsMode(v == '3' ? 0 : v == '6' ? 1 : 2);
            } else if (key == "up") {
                SetUpscaler(v == 'f' ? 0 : 1);
            } else if (key == "rcas") {
                SetRcas(v == 'h' ? 0 : v == 'm' ? 1 : v == 'l' ? 2 : 3);
            } else if (key == "tab" || key == "row" || key == "step" || key == "lang") {
                // sotc: the menu's tab, row, a step of the chosen row (1 / -1) or its language
                const std::string value = text.substr(key.size() + 1);
                if (key == "tab") {
                    menu_tab = std::clamp(std::atoi(value.c_str()), 0, kTabCount - 1);
                } else if (key == "row") {
                    menu_row[size_t(menu_tab)] = std::max(0, std::atoi(value.c_str()));
                } else if (key == "step") {
                    menu_inputs.push_back(std::atoi(value.c_str()) < 0 ? kInLeft : kInRight);
                } else {
                    menu_lang.store(LangFromCode(value), std::memory_order_relaxed);
                }
            }
            std::fprintf(stderr, "SOTC SET: %s\n", line);
        }
    }
    if (menu_open) {
        DrawMenu();
    }
    float fps_bottom = 0.0f;
    // sotc: the drawer (the side menu) hides the performance bar while it is open.
    const bool drawer_is_open = drawer_open.load(std::memory_order_relaxed);
    if (PerfBarOn() && !menu_open && !drawer_is_open) {
        PerfBar();
    } else if (OverlayOn() && !menu_open && !drawer_is_open) {
        fps_bottom = FpsCounter();
    }
    Touch::Draw();  // sotc: the on-screen controls, under the drawer
    if (DrawerEnabled()) {
        DrawDrawer();
    }
    if (ToastShown()) {
        Toast();
    }
    if (const char* label = upscaler_label.load(std::memory_order_relaxed)) {
        UpscalerLabel(label, fps_bottom);
    }
    if (text_entry_active) {
        TextEntryBox();
    }
    if (list_active && !menu_open) {
        SaveListBox();
    }
    ImGui::Render();

    const vk::RenderingAttachmentInfo attachment{
        .imageView = view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmdbuf.beginRendering(vk::RenderingInfo{
        .renderArea = {{0, 0}, extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    });
    {
        // Font atlas uploads submit to the graphics queue themselves.
        std::scoped_lock submit_lock{Vulkan::Scheduler::submit_mutex};
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmdbuf);
    }
    cmdbuf.endRendering();
}

}  // namespace BbOverlay

// sotc-android: the performance bar (the FPS monitor of the quick drawer). The pad's L3 + R3 opens
// the drawer now (the runtime's own L3 + R3 is gone).
extern "C" void bbgpu_toggle_perf_bar(void) {
    BbOverlay::SetPerfBar(!BbOverlay::PerfBarOn());
    std::fprintf(stderr, "SOTC performance bar %s\n", BbOverlay::PerfBarOn() ? "shown" : "hidden");
}

// sotc-android: toggle the quick drawer (the side menu) from the runtime's polled gamepad state.
// Called from runtime_pad.c when L3 + R3 are pressed together (rising edge).
extern "C" void bbgpu_toggle_drawer(void) {
    BbOverlay::ToggleDrawer();
}

// sotc-android: the on-screen touch controls' pad state (PS4 button bits; sticks 0..255, -1: not
// touched). The runtime's pad sample (runtime_pad.c) adds it to the game's input. 1 when anything
// is held.
extern "C" int bbgpu_touch_pad(uint32_t* buttons, int sticks[4]) {
    const u32 b = BbOverlay::Touch::out_buttons.load(std::memory_order_relaxed);
    int any = b != 0;
    *buttons = b;
    for (int i = 0; i < 4; ++i) {
        sticks[i] = BbOverlay::Touch::out_stick[i].load(std::memory_order_relaxed);
        any |= sticks[i] >= 0;
    }
    return any;
}

// sotc-android: the physical controller's state, from each pad sample: whether one is connected
// and whether it has input now (the touch controls hide while it is in use).
extern "C" void bbgpu_physical_pad(int connected, int input) {
    BbOverlay::Touch::pad_connected.store(connected != 0, std::memory_order_relaxed);
    if (connected && input) {
        BbOverlay::Touch::last_pad_ms.store(BbOverlay::Touch::NowMs(), std::memory_order_relaxed);
    }
}
