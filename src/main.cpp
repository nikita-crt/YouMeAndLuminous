// You Me and Luminous — PSP Launcher, VN Runtime & Live Digital Museum (480x272)
// Soft late-2000s anime VN / lolita summer elegance. Contains NO game assets.

#include "logo_data.h"
#include "movie_screen.hpp"
#include "mpeg_player.hpp"
#include "museum.hpp"
#include "thumb_cache.hpp"
#include "music_player.hpp"
#include "soft_ui.hpp"
#include "theme.hpp"
#include "vn_engine.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_mixer.h>
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <exception>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

#ifdef __PSP__
#include <pspctrl.h>
#include <pspkernel.h>
#include <psppower.h>
#include <psputility.h>
#include <atomic>
static std::atomic<bool> g_psp_resumed{false};
static int psp_power_callback(int, int power_info, void *) {
    if (power_info & PSP_POWER_CB_RESUME_COMPLETE)
        g_psp_resumed.store(true, std::memory_order_release);
    return 0;
}
static int psp_power_cb_thread(SceSize, void *) {
    const int cbid = sceKernelCreateCallback("LuminousPowerCB", psp_power_callback, nullptr);
    if (cbid >= 0)
        scePowerRegisterCallback(0, cbid);
    sceKernelSleepThreadCB();
    return 0;
}
static void register_psp_power_callback() {
    const SceUID thid = sceKernelCreateThread("luminous_power_cb", psp_power_cb_thread, 0x11, 0xFA0, 0, nullptr);
    if (thid >= 0)
        sceKernelStartThread(thid, 0, nullptr);
}
#endif

namespace {

constexpr int kScreenW = 480;
constexpr int kScreenH = 272;
constexpr const char *kVersion = "0.3.15";

static std::string detect_player_name() {
#ifdef __PSP__
    char nick[128] = {};
    if (sceUtilityGetSystemParamString(PSP_SYSTEMPARAM_ID_STRING_NICKNAME, nick, sizeof(nick)) == 0 &&
        nick[0] != '\0') {
        return std::string(nick);
    }
#else
    if (const char *u = std::getenv("USER"); u && u[0] != '\0')
        return std::string(u);
    if (const char *u = std::getenv("USERNAME"); u && u[0] != '\0')
        return std::string(u);
#endif
    return "Player";
}

// Lightweight crash log + unclean-exit breadcrumb (works on PSP, Linux & Windows).
// Keeps crash.log at <data_dir>/crash.log and tracks last state in <data_dir>/last_session.txt.
char g_crash_log_path[256] = {};
char g_crash_session_path[256] = {};
char g_crash_ctx[384] = "init";

void append_crash_line(const char *kind, const char *detail) {
    if (g_crash_log_path[0] == '\0')
        return;
    std::FILE *f = std::fopen(g_crash_log_path, "ab");
    if (f == nullptr)
        return;
    // Cap crash.log around 64 KB so it never bloats the Memory Stick.
    std::fseek(f, 0, SEEK_END);
    if (std::ftell(f) > 65536L) {
        std::fclose(f);
        f = std::fopen(g_crash_log_path, "wb");
        if (f == nullptr)
            return;
    }
    std::time_t now = std::time(nullptr);
    std::tm *lt = std::localtime(&now);
    char ts[32] = "unknown";
    if (lt != nullptr)
        std::strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", lt);
    std::fprintf(f, "[%s] v%s %s: %s | ctx=%s\n", ts, kVersion, kind, detail, g_crash_ctx);
    std::fclose(f);
}

void crash_signal_handler(int sig) {
    const char *name = "SIG";
    if (sig == SIGSEGV)
        name = "SIGSEGV";
    else if (sig == SIGABRT)
        name = "SIGABRT";
    else if (sig == SIGFPE)
        name = "SIGFPE";
    else if (sig == SIGILL)
        name = "SIGILL";
#ifdef SIGBUS
    else if (sig == SIGBUS)
        name = "SIGBUS";
#endif
    append_crash_line("SIGNAL", name);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void crash_terminate_handler() {
    append_crash_line("TERMINATE", "uncaught C++ exception");
    std::abort();
}

void record_crash_breadcrumb(const char *screen_name, const std::string &scenario, std::size_t pc,
                             const std::string &bg, const std::string &voice, const std::string &movie) {
    std::snprintf(g_crash_ctx, sizeof g_crash_ctx, "screen=%s sc=%s pc=%zu bg=%s voice=%s movie=%s",
                  screen_name, scenario.c_str(), pc, bg.c_str(), voice.c_str(), movie.c_str());
    if (g_crash_session_path[0] == '\0')
        return;
    std::ofstream out(g_crash_session_path, std::ios::trunc);
    if (out)
        out << "clean_exit=0\n" << "version=" << kVersion << '\n' << g_crash_ctx << '\n';
}

void mark_clean_exit() {
    if (g_crash_session_path[0] == '\0')
        return;
    std::ofstream out(g_crash_session_path, std::ios::trunc);
    if (out)
        out << "clean_exit=1\n" << "version=" << kVersion << '\n';
}

void init_crash_logger(const std::string &data_dir) {
    std::snprintf(g_crash_log_path, sizeof g_crash_log_path, "%s/crash.log", data_dir.c_str());
    std::snprintf(g_crash_session_path, sizeof g_crash_session_path, "%s/last_session.txt", data_dir.c_str());
    // If previous run did not exit cleanly (e.g., hard PSP kernel exception/freeze), record its last state!
    {
        std::ifstream in(g_crash_session_path);
        if (in) {
            bool clean = false;
            std::string prev_ctx;
            for (std::string line; std::getline(in, line);) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
                    line.pop_back();
                if (line == "clean_exit=1")
                    clean = true;
                else if (line.rfind("screen=", 0) == 0)
                    prev_ctx = line;
            }
            if (!clean && !prev_ctx.empty()) {
                std::snprintf(g_crash_ctx, sizeof g_crash_ctx, "%s", prev_ctx.c_str());
                append_crash_line("UNCLEAN_EXIT", "previous session crashed or froze");
            }
        }
    }
    std::set_terminate(crash_terminate_handler);
    std::signal(SIGSEGV, crash_signal_handler);
    std::signal(SIGABRT, crash_signal_handler);
    std::signal(SIGFPE, crash_signal_handler);
    std::signal(SIGILL, crash_signal_handler);
#ifdef SIGBUS
    std::signal(SIGBUS, crash_signal_handler);
#endif
    record_crash_breadcrumb("Startup", "", 0, "", "", "");
}

bool check_has_voices(const std::string &data_dir) {
    {
        std::ifstream pak(data_dir + "/voice.pak", std::ios::binary);
        if (pak)
            return true;
    }
    DIR *dir = opendir((data_dir + "/voice").c_str());
    if (dir == nullptr)
        return false;
    bool found = false;
    while (struct dirent *ent = readdir(dir)) {
        const std::string name = ent->d_name;
        if (name.size() > 4 && name.substr(name.size() - 4) == ".ogg") {
            found = true;
            break;
        }
    }
    closedir(dir);
    return found;
}

void make_dir_simple(const std::string &path) {
#ifdef _WIN32
    _mkdir(path.c_str());
#else
    mkdir(path.c_str(), 0755);
#endif
}

bool copy_file_binary(const std::string &src_path, const std::string &dst_path) {
    std::ifstream in(src_path, std::ios::binary);
    if (!in)
        return false;
    std::ofstream out(dst_path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    char buf[16384];
    while (in) {
        in.read(buf, sizeof buf);
        const std::streamsize n = in.gcount();
        if (n > 0)
            out.write(buf, n);
    }
    return static_cast<bool>(out);
}

// Saves a CG/BG (native 480x272) into Collection AND on PSP into ms0:/PICTURE/ & ms0:/PSP/PHOTO/
// so it can be viewed in XMB Photos and set straight as a PSP wallpaper!
bool save_cg_to_collection_and_photos(const std::string &data_dir, const std::string &collection_dir,
                                      const std::string &cg_stem, bool is_char, std::string &out_msg) {
    if (cg_stem.empty() || cg_stem == "black" || cg_stem == "white" ||
        cg_stem.find(',') != std::string::npos) {
        out_msg = "No CG to save here";
        return false;
    }
    const std::string src = data_dir + (is_char ? "/char/" : "/bg/") + cg_stem + ".png";
    make_dir_simple(collection_dir);
    const bool ok_col = copy_file_binary(src, collection_dir + "/" + cg_stem + ".png");
    if (!ok_col) {
        out_msg = "Failed to save " + cg_stem;
        return false;
    }
#ifdef __PSP__
    make_dir_simple("ms0:/PICTURE");
    make_dir_simple("ms0:/PSP/PHOTO");
    const bool ok_pic = copy_file_binary(src, "ms0:/PICTURE/" + cg_stem + ".png");
    const bool ok_pho = copy_file_binary(src, "ms0:/PSP/PHOTO/" + cg_stem + ".png");
    if (ok_pic || ok_pho) {
        out_msg = "Saved to Collection & PSP Photos!";
        return true;
    }
#endif
    out_msg = "Saved to collection/" + cg_stem + ".png!";
    return true;
}

enum class GalleryCat {
    AllCg = 0,
    EventCg = 1,
    Scenery = 2,
    Unlocked = 3,
    Sprites = 4,
    Count = 5,
};

const char *gallery_cat_name(GalleryCat c) {
    switch (c) {
    case GalleryCat::AllCg:
        return "All CG";
    case GalleryCat::EventCg:
        return "Event CG";
    case GalleryCat::Scenery:
        return "Scenery";
    case GalleryCat::Unlocked:
        return "Unlocked";
    case GalleryCat::Sprites:
        return "Sprites";
    default:
        return "All CG";
    }
}

bool is_event_cg_entry(const std::string &name) {
    if (name.size() >= 2) {
        const char c0 = static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])));
        const char c1 = static_cast<char>(std::tolower(static_cast<unsigned char>(name[1])));
        if (c0 == 'e' && std::isalpha(static_cast<unsigned char>(c1)))
            return true;
        if (c0 == 's' && c1 == 'p')
            return true;
    }
    return false;
}

std::vector<lr::MuseumEntry> filter_gallery(const lr::Museum &museum, const lr::VnEngine &vn,
                                            GalleryCat cat) {
    if (cat == GalleryCat::Sprites)
        return museum.char_images();
    const auto &bg = museum.bg_images();
    if (cat == GalleryCat::AllCg)
        return bg;
    std::vector<lr::MuseumEntry> out;
    out.reserve(bg.size());
    for (const auto &e : bg) {
        if (cat == GalleryCat::EventCg && is_event_cg_entry(e.name))
            out.push_back(e);
        else if (cat == GalleryCat::Scenery && !is_event_cg_entry(e.name))
            out.push_back(e);
        else if (cat == GalleryCat::Unlocked && vn.is_cg_seen(e.name))
            out.push_back(e);
    }
    return out;
}

using Color = lr::UiColor;
const lr::UiTheme *g_theme = &lr::get_theme(lr::ThemeId::NightRabbit);

enum class Screen {
    Main,
    Playing,
    PauseMenu,
    SaveLoad,
    Flowchart,
    MoviePlayer,
    Museum,
    Room,
    PlayNotice,
    ExtrasNotice,
    Settings,
    TextBoxSettings,
    ControlsSettings,
    FakeReboot
};

struct FlowNode {
    const char *scenario;
    const char *label;
    int col; // 0 = Common, 1 = Routes, 2 = Epilogue
    int row;
    int accent_slot;
};

static const FlowNode kFlowNodes[] = {
    {"a0001", "Prologue", 0, 0, 0},     {"a0111", "Rooftop", 0, 1, 1},
    {"a1111", "Act I", 0, 2, 2},        {"a2111", "Miyuki", 0, 3, 5},
    {"a3111", "Aoi", 1, 0, 1},          {"c4201", "Route C1", 1, 1, 3},
    {"c5111", "Route C2", 1, 2, 4},     {"e1111a", "Ending I", 1, 3, 2},
    {"e2201", "Ending II", 2, 0, 5},
};
constexpr int kFlowNodeCount = static_cast<int>(sizeof(kFlowNodes) / sizeof(kFlowNodes[0]));

struct RoomInfo {
    const char *title;
    const char *subtitle;
    int accent_slot;
    const char *body[8];
    int line_count;
};

static const RoomInfo kRooms[] = {
    {
        "History",
        "Origin & PSP port notes",
        0,
        {
            "You Me and Luminous brings You and Me and Her (Totono)",
            "to PlayStation Portable as a native homebrew engine.",
            "",
            "The PC release runs on Nitroplus NPK3 (.npk / .nut).",
            "This project converts your local .npk archives into",
            "compact PSP-ready scripts, images, video, and audio.",
            "",
            "Content notice: 18+ / Psychological & adult themes.",
        },
        8,
    },
    {
        "Music & SFX",
        "Soundtrack player",
        1,
        {},
        0,
    },
    {
        "Gallery",
        "BG / CG & sprite viewer",
        2,
        {},
        0,
    },
    {
        "Scripts",
        "Nitroplus NPK3 & Squirrel tech",
        3,
        {
            "NPK3 archives: AES-256-CBC + zstd, Squirrel .nut.",
            "script.npk: 671 scenes, 16,785 lines (English).",
            "",
            "  cg.npk     ->  991 BGs/CGs & 835 sprites",
            "  sound.npk  ->  BGM & 333 SFX (.ogg)",
            "  voice.npk  ->  7,765 voices (voice.pak)",
            "  dx.npk     ->  opening (MPEG-1, 24 fps)",
        },
        7,
    },
    {
        "Stats",
        "Local & PC summary",
        4,
        {},
        0,
    },
    {
        "Collection",
        "Your own scans & photos",
        5,
        {},
        0,
    },
};

Color room_accent(int slot) {
    const auto &t = *g_theme;
    switch (slot) {
    case 0:
        return t.accent;
    case 1:
        return t.lavender;
    case 2:
        return t.gold;
    case 3:
        return t.mint;
    case 4:
        return t.light_ui ? Color{208, 122, 68, 255} : Color{248, 186, 134, 255};
    case 5:
        return t.light_ui ? Color{204, 102, 148, 255} : Color{246, 162, 198, 255};
    default:
        return t.accent;
    }
}

constexpr int kRoomCount = static_cast<int>(sizeof(kRooms) / sizeof(kRooms[0]));
constexpr int kRoomHistory = 0;
constexpr int kRoomMusic = 1;
constexpr int kRoomGallery = 2;
constexpr int kRoomScripts = 3;
constexpr int kRoomStats = 4;
constexpr int kRoomCollection = 5;

bool g_running = true;

enum PspButton {
    kBtnUp = 1u << 0,
    kBtnDown = 1u << 1,
    kBtnLeft = 1u << 2,
    kBtnRight = 1u << 3,
    kBtnAccept = 1u << 4,
    kBtnBack = 1u << 5,
    kBtnStart = 1u << 6,
    kBtnTriangle = 1u << 7,
    kBtnL = 1u << 8,
    kBtnR = 1u << 9,
    kBtnSquare = 1u << 10,
    kBtnSelect = 1u << 11,
};

std::uint32_t bind_to_mask(lr::PspBindId id) {
    switch (id) {
    case lr::PspBindId::Cross:
        return kBtnAccept;
    case lr::PspBindId::Circle:
        return kBtnBack;
    case lr::PspBindId::Triangle:
        return kBtnTriangle;
    case lr::PspBindId::Square:
        return kBtnSquare;
    case lr::PspBindId::LTrigger:
        return kBtnL;
    case lr::PspBindId::RTrigger:
        return kBtnR;
    case lr::PspBindId::Start:
        return kBtnStart;
    case lr::PspBindId::Select:
        return kBtnSelect;
    default:
        return kBtnAccept;
    }
}

#ifdef __PSP__
std::uint32_t read_psp_buttons() {
    SceCtrlData pad{};
    sceCtrlPeekBufferPositive(&pad, 1);
    std::uint32_t mask = 0;
    if (pad.Buttons & PSP_CTRL_UP)
        mask |= kBtnUp;
    if (pad.Buttons & PSP_CTRL_DOWN)
        mask |= kBtnDown;
    if (pad.Buttons & PSP_CTRL_LEFT)
        mask |= kBtnLeft;
    if (pad.Buttons & PSP_CTRL_RIGHT)
        mask |= kBtnRight;
    if (pad.Buttons & PSP_CTRL_CROSS)
        mask |= kBtnAccept;
    if (pad.Buttons & PSP_CTRL_CIRCLE)
        mask |= kBtnBack;
    if (pad.Buttons & PSP_CTRL_START)
        mask |= kBtnStart;
    if (pad.Buttons & PSP_CTRL_SELECT)
        mask |= kBtnSelect;
    if (pad.Buttons & PSP_CTRL_TRIANGLE)
        mask |= kBtnTriangle;
    if (pad.Buttons & PSP_CTRL_SQUARE)
        mask |= kBtnSquare;
    if (pad.Buttons & PSP_CTRL_LTRIGGER)
        mask |= kBtnL;
    if (pad.Buttons & PSP_CTRL_RTRIGGER)
        mask |= kBtnR;
    return mask;
}
#else
std::uint32_t read_psp_buttons() {
    return 0;
}
#endif

std::string find_data_dir() {
    static const char *const kCandidates[] = {
        "ms0:/PSP/GAME/YouMeAndLuminous/data",
        "data",
        "psp_data",
    };
    for (const char *path : kCandidates) {
        std::ifstream test(std::string(path) + "/scripts/order.txt");
        if (test)
            return path;
    }
    return "data";
}

std::string find_collection_dir(const std::string &data_dir) {
    if (data_dir.size() >= 5 && data_dir.substr(data_dir.size() - 5) == "/data") {
        return data_dir.substr(0, data_dir.size() - 5) + "/collection";
    }
    return "collection";
}

std::string truncate_str(const std::string &s, std::size_t max_len) {
    if (s.size() <= max_len)
        return s;
    if (max_len <= 2)
        return s.substr(0, max_len);
    return s.substr(0, max_len - 2) + "..";
}

void draw_title(int x, int y, const char *text) {
    lr::soft_text().draw_shadow(x, y, text, g_theme->title_text, g_theme->title_shadow, 19,
                                lr::FontKind::Title);
}

void draw_subtitle(int x, int y, const char *text, Color c) {
    const Color shadow = g_theme->light_ui ? Color{28, 58, 128, 155} : Color{12, 12, 28, 150};
    lr::soft_text().draw_shadow(x, y, text, c, shadow, 11, lr::FontKind::Body);
}

void draw_button(SDL_Renderer *r, int x, int y, int w, int h, const char *label, bool selected,
                 Color accent) {
    const auto &t = *g_theme;
    const Color bg = selected ? t.btn_sel_bg : t.btn_bg;
    const Color outer = selected ? (t.light_ui ? Color{255, 255, 255, 235} : accent) : t.btn_border_idle;
    const Color inner = selected ? Color{255, 255, 255, 110} : t.panel_inner;
    const Color label_c = selected ? Color{255, 255, 255, 255} : t.text;

    lr::ui_draw_double_card(r, x, y, w, h, 10, bg, outer, inner, t.panel_shadow);
    if (selected) {
        lr::ui_draw_ribbon_bow(r, x + 16, y + h / 2, Color{255, 255, 255, 225},
                               t.light_ui ? Color{198, 222, 255, 255} : t.gold);
    } else {
        lr::ui_draw_diamond(r, x + 16, y + h / 2, 3, t.btn_stripe_idle);
    }
    lr::soft_text().draw(x + 28, y + (h - 15) / 2, label, label_c, 12, lr::FontKind::Body);
}

void draw_slider_row(SDL_Renderer *r, int x, int y, int w, int h, const char *label, const char *left_tag,
                     const char *right_tag, int value, int min_v, int max_v, bool selected, Color accent) {
    const auto &t = *g_theme;
    lr::SoftText &st = lr::soft_text();
    const Color bg = selected ? t.btn_sel_bg : t.btn_bg;
    const Color outer = selected ? (t.light_ui ? Color{255, 255, 255, 235} : accent) : t.btn_border_idle;
    const Color inner = selected ? Color{255, 255, 255, 100} : t.panel_inner;
    const Color txt_c = selected ? Color{255, 255, 255, 255} : t.text;
    const Color muted_c = selected ? Color{226, 236, 255, 255} : t.muted;

    lr::ui_draw_double_card(r, x, y, w, h, 9, bg, outer, inner, t.panel_shadow);
    if (selected) {
        lr::ui_draw_ribbon_bow(r, x + 14, y + h / 2, Color{255, 255, 255, 225},
                               t.light_ui ? Color{198, 222, 255, 255} : t.gold);
    } else {
        lr::ui_draw_diamond(r, x + 14, y + h / 2, 2, t.btn_stripe_idle);
    }
    st.draw(x + 25, y + (h - 14) / 2, label, txt_c, 11, lr::FontKind::Body);

    // Rounded slider track on the right half
    const int lx = x + w - 188;
    const int track_x = x + w - 146;
    const int track_w = 96;
    const int track_y = y + h / 2 - 2;
    const int rx = track_x + track_w + 8;

    st.draw(lx, y + (h - 13) / 2, left_tag, muted_c, 10, lr::FontKind::Body);
    lr::ui_fill_round_rect(r, track_x, track_y, track_w, 5, 2,
                           selected ? Color{255, 255, 255, 92} : t.divider);
    const float frac =
        (max_v > min_v) ? static_cast<float>(value - min_v) / static_cast<float>(max_v - min_v) : 0.f;
    const int knob_x = track_x + static_cast<int>(frac * static_cast<float>(track_w));
    lr::ui_fill_round_rect(r, track_x, track_y, std::max(4, knob_x - track_x), 5, 2,
                           selected ? Color{255, 255, 255, 228} : accent);
    lr::ui_fill_circle(r, knob_x, track_y + 2, 5, selected ? Color{255, 255, 255, 255} : t.panel_bg);
    lr::ui_fill_circle(r, knob_x, track_y + 2, 3, selected ? accent : accent);
    st.draw(rx, y + (h - 13) / 2, right_tag, muted_c, 10, lr::FontKind::Body);
}

void draw_toggle_row(SDL_Renderer *r, int x, int y, int w, int h, const char *label, bool checked,
                     bool selected, Color accent) {
    const auto &t = *g_theme;
    lr::SoftText &st = lr::soft_text();
    const Color bg = selected ? t.btn_sel_bg : t.btn_bg;
    const Color outer = selected ? (t.light_ui ? Color{255, 255, 255, 235} : accent) : t.btn_border_idle;
    const Color inner = selected ? Color{255, 255, 255, 100} : t.panel_inner;
    const Color txt_c = selected ? Color{255, 255, 255, 255} : t.text;

    lr::ui_draw_double_card(r, x, y, w, h, 9, bg, outer, inner, t.panel_shadow);
    if (selected) {
        lr::ui_draw_ribbon_bow(r, x + 14, y + h / 2, Color{255, 255, 255, 225},
                               t.light_ui ? Color{198, 222, 255, 255} : t.gold);
    } else {
        lr::ui_draw_diamond(r, x + 14, y + h / 2, 2, t.btn_stripe_idle);
    }
    st.draw(x + 25, y + (h - 14) / 2, label, txt_c, 11, lr::FontKind::Body);

    // Cute rounded checkbox + On/Off pill on the right
    const int cb_x = x + w - 58;
    const int cb_y = y + (h - 12) / 2;
    lr::ui_fill_round_rect(r, cb_x, cb_y, 12, 12, 4,
                           checked ? (selected ? Color{255, 255, 255, 245} : accent)
                                   : Color{255, 255, 255, 120});
    lr::ui_stroke_round_rect(r, cb_x, cb_y, 12, 12, 4, selected ? Color{255, 255, 255, 235} : accent);
    if (checked) {
        lr::ui_draw_diamond(r, cb_x + 6, cb_y + 6, 3,
                            selected ? (t.light_ui ? Color{52, 98, 188, 255} : t.panel_bg)
                                     : Color{255, 255, 255, 255});
    }
    st.draw(cb_x + 18, y + (h - 14) / 2, checked ? "On" : "Off", txt_c, 11, lr::FontKind::Body);
}

void draw_room_card(SDL_Renderer *r, int x, int y, int w, int h, const RoomInfo &room, bool selected) {
    const auto &t = *g_theme;
    const Color accent = room_accent(room.accent_slot);
    const Color body =
        selected ? (t.light_ui ? Color{255, 255, 255, 248} : Color{40, 44, 86, 242}) : t.panel_bg;
    lr::ui_draw_double_card(r, x, y, w, h, 10, body, selected ? accent : t.btn_border_idle,
                            selected ? Color{accent.r, accent.g, accent.b, 90} : t.panel_inner,
                            t.panel_shadow);
    if (selected) {
        lr::ui_draw_ribbon_bow(r, x + w - 18, y + 16, accent,
                               t.light_ui ? Color{255, 255, 255, 255} : t.gold);
    } else {
        lr::ui_draw_diamond(r, x + w - 16, y + 16, 3, accent);
    }
    lr::soft_text().draw(x + 14, y + 8, room.title, t.text, 14, lr::FontKind::Title);
    lr::soft_text().draw(x + 14, y + 29, room.subtitle, t.muted, 11, lr::FontKind::Body);
}

void draw_fit_texture(SDL_Renderer *r, SDL_Texture *tex, int tw, int th, int bx, int by, int bw, int bh) {
    if (tex == nullptr || tw <= 0 || th <= 0 || bw <= 0 || bh <= 0)
        return;
    const float scale = std::min(static_cast<float>(bw) / static_cast<float>(tw),
                                 static_cast<float>(bh) / static_cast<float>(th));
    const int dw = std::max(1, static_cast<int>(tw * scale));
    const int dh = std::max(1, static_cast<int>(th * scale));
    SDL_Rect dst{bx + (bw - dw) / 2, by + (bh - dh) / 2, dw, dh};
    SDL_RenderCopy(r, tex, nullptr, &dst);
}

void draw_scrollbar(SDL_Renderer *r, int x, int y, int h, int count, int scroll, int visible) {
    if (count <= visible)
        return;
    lr::ui_fill_round_rect(r, x, y, 4, h, 2, g_theme->divider);
    const int thumb_h = std::max(12, h * visible / count);
    const int max_scroll = count - visible;
    const int thumb_y = y + (h - thumb_h) * scroll / max_scroll;
    lr::ui_fill_round_rect(r, x, thumb_y, 4, thumb_h, 2, g_theme->accent);
}

void draw_footer_icons(SDL_Renderer *r, const std::vector<lr::PromptItem> &items, const char *ver = nullptr) {
    const auto &t = *g_theme;
    lr::ui_fill(r, 0, kScreenH - 22, kScreenW, 22, t.footer_bg);
    lr::ui_fill(r, 0, kScreenH - 22, kScreenW, 1, {255, 255, 255, 78});
    if (ver != nullptr) {
        lr::ui_draw_prompt_bar(r, 14, kScreenH - 11, items, t.footer_text, 10, 12);
        lr::soft_text().draw(428, kScreenH - 18, ver, t.footer_ver, 10, lr::FontKind::Body);
    } else {
        lr::ui_draw_prompt_bar_center(r, kScreenW / 2, kScreenH - 11, items, t.footer_text, 10, 11);
    }
}

lr::ButtonIcon bind_to_icon(lr::PspBindId id) {
    switch (id) {
    case lr::PspBindId::Cross:
        return lr::ButtonIcon::Cross;
    case lr::PspBindId::Circle:
        return lr::ButtonIcon::Circle;
    case lr::PspBindId::Triangle:
        return lr::ButtonIcon::Triangle;
    case lr::PspBindId::Square:
        return lr::ButtonIcon::Square;
    case lr::PspBindId::LTrigger:
        return lr::ButtonIcon::L;
    case lr::PspBindId::RTrigger:
        return lr::ButtonIcon::R;
    case lr::PspBindId::Start:
        return lr::ButtonIcon::Start;
    case lr::PspBindId::Select:
        return lr::ButtonIcon::Select;
    default:
        return lr::ButtonIcon::Cross;
    }
}

void render_image_room(SDL_Renderer *r, lr::Museum &museum, const std::vector<lr::MuseumEntry> &items,
                       int &sel, int &scroll, const char *mode_label, const char *empty_line1,
                       const char *empty_line2, Color accent, const lr::VnEngine *vn_for_seen = nullptr,
                       bool show_seen_mark = false) {
    const auto &t = *g_theme;
    lr::SoftText &st = lr::soft_text();
    lr::ui_draw_double_card(r, 20, 56, 440, 182, 12, t.panel_bg, accent, t.panel_inner, t.panel_shadow);

    if (items.empty()) {
        st.draw_center(kScreenW / 2, 108, empty_line1, t.muted, 11, lr::FontKind::Body);
        st.draw_center(kScreenW / 2, 128, empty_line2, t.gold, 11, lr::FontKind::Body);
        st.draw_center(kScreenW / 2, 160, "No game images are ever bundled in git.", t.text, 11,
                       lr::FontKind::Body);
        return;
    }

    constexpr int kRows = 7;
    sel = std::max(0, std::min(sel, static_cast<int>(items.size()) - 1));
    lr::clamp_scroll(sel, scroll, static_cast<int>(items.size()), kRows);

    char hdr[64];
    std::snprintf(hdr, sizeof hdr, "%s  (%d / %zu)", mode_label, sel + 1, items.size());
    st.draw(32, 63, hdr, accent, 11, lr::FontKind::Body);
    lr::ui_draw_lace_divider(r, 30, 81, 152, t.divider, accent);

    for (int row = 0; row < kRows; ++row) {
        const int idx = scroll + row;
        if (idx >= static_cast<int>(items.size()))
            break;
        const bool is_sel = (idx == sel);
        const int ry = 87 + row * 20;
        const auto &entry = items[static_cast<std::size_t>(idx)];
        if (is_sel)
            lr::ui_fill_round_rect(r, 28, ry - 1, 148, 18, 7, t.list_sel_bg);
        if (show_seen_mark && vn_for_seen != nullptr && vn_for_seen->is_cg_seen(entry.name)) {
            lr::ui_fill_circle(r, 32, ry + 8, 2, t.mint);
        }
        st.draw(show_seen_mark ? 39 : 36, ry, truncate_str(entry.name, 16), is_sel ? t.text : t.muted, 11,
                lr::FontKind::Body);
    }
    draw_scrollbar(r, 180, 88, kRows * 20 - 4, static_cast<int>(items.size()), scroll, kRows);

    constexpr int px = 194, py = 66, pw = 254, ph = 148;
    lr::ui_fill_round_rect(r, px, py, pw, ph, 8, t.preview_bg);
    lr::ui_stroke_round_rect(r, px, py, pw, ph, 8, t.btn_border_idle);

    const auto &cur = items[static_cast<std::size_t>(sel)];
    int tw = 0, th = 0;
    SDL_Texture *tex = museum.get_preview(cur.path, tw, th, false);
    if (tex != nullptr) {
        draw_fit_texture(r, tex, tw, th, px + 3, py + 3, pw - 6, ph - 6);
        char meta[64];
        std::snprintf(meta, sizeof meta, "%s  ·  %d × %d", truncate_str(cur.name, 20).c_str(), tw, th);
        st.draw_center(px + pw / 2, py + ph + 4, meta, t.muted, 10, lr::FontKind::Body);
    } else {
        st.draw_center(px + pw / 2, py + ph / 2 - 6, "Unable to load image", t.warn, 11, lr::FontKind::Body);
    }
}

void render_image_grid(SDL_Renderer *r, ThumbCache &thumbs, const std::string &data_dir,
                       const std::vector<lr::MuseumEntry> &items, int &sel, const char *mode_label,
                       const char *empty_line1, const char *empty_line2, Color accent,
                       const lr::VnEngine *vn_for_seen = nullptr, bool show_seen_mark = false) {
    const auto &t = *g_theme;
    lr::SoftText &st = lr::soft_text();
    lr::ui_draw_double_card(r, 20, 56, 440, 182, 12, t.panel_bg, accent, t.panel_inner, t.panel_shadow);
    if (items.empty()) {
        st.draw_center(kScreenW / 2, 108, empty_line1, t.muted, 11, lr::FontKind::Body);
        st.draw_center(kScreenW / 2, 128, empty_line2, t.gold, 11, lr::FontKind::Body);
        return;
    }
    constexpr int kCols = 4;
    constexpr int kRows = 2;
    constexpr int kPerPage = kCols * kRows;
    const int n = static_cast<int>(items.size());
    sel = std::max(0, std::min(sel, n - 1));
    const int page = sel / kPerPage;
    const int pages = (n + kPerPage - 1) / kPerPage;

    char hdr[64];
    std::snprintf(hdr, sizeof hdr, "%s  ·  %d / %d  (Page %d/%d)", mode_label, sel + 1, n, page + 1, pages);
    st.draw(32, 62, hdr, accent, 10, lr::FontKind::Body);

    for (int i = 0; i < kPerPage; ++i) {
        const int idx = page * kPerPage + i;
        if (idx >= n)
            break;
        const int c = i % kCols;
        const int row = i / kCols;
        const int cx = 30 + c * 107;
        const int cy = 81 + row * 76;
        const bool is_sel = (idx == sel);
        const auto &e = items[static_cast<std::size_t>(idx)];

        lr::ui_fill_round_rect(r, cx, cy, 100, 70, 6, is_sel ? t.btn_sel_bg : t.preview_bg);
        SDL_Texture *tex = thumbs.get(data_dir, e.path);
        if (tex != nullptr) {
            SDL_Rect td{cx + 2, cy + 2, 96, 52};
            SDL_RenderCopy(r, tex, nullptr, &td);
        } else {
            lr::ui_draw_diamond(r, cx + 50, cy + 28, 3, accent);
        }
        lr::ui_stroke_round_rect(r, cx, cy, 100, 70, 6,
                                 is_sel ? Color{255, 255, 255, 255} : t.btn_border_idle);
        if (show_seen_mark && vn_for_seen != nullptr && vn_for_seen->is_cg_seen(e.name)) {
            lr::ui_fill_circle(r, cx + 9, cy + 9, 3, t.mint);
        }
        st.draw_center(cx + 50, cy + 55, truncate_str(e.name, 12),
                       is_sel ? Color{255, 255, 255, 255} : t.muted, 8, lr::FontKind::Body);
    }
}

void render_fullscreen_preview(SDL_Renderer *r, lr::Museum &museum, const std::vector<lr::MuseumEntry> &items,
                               int sel, bool hide_hud, bool can_jump_scene, const std::string &toast_msg) {
    lr::ui_fill(r, 0, 0, kScreenW, kScreenH, {0, 0, 0, 255});
    if (items.empty())
        return;
    sel = std::max(0, std::min(sel, static_cast<int>(items.size()) - 1));
    const auto &cur = items[static_cast<std::size_t>(sel)];
    int tw = 0, th = 0;
    SDL_Texture *tex = museum.get_preview(cur.path, tw, th, true);
    if (tex != nullptr)
        draw_fit_texture(r, tex, tw, th, 0, 0, kScreenW, kScreenH);
    if (!toast_msg.empty()) {
        const int tw_px =
            std::max(118, lr::soft_text().measure_width(toast_msg, 10, lr::FontKind::Body) + 24);
        lr::ui_fill_round_rect(r, 12, 10, tw_px, 20, 10, {36, 136, 102, 230});
        lr::soft_text().draw_center(12 + tw_px / 2, 13, toast_msg, {255, 255, 255, 255}, 10,
                                    lr::FontKind::Body);
    }
    if (hide_hud)
        return;
    lr::ui_fill(r, 0, kScreenH - 22, kScreenW, 22, {12, 16, 36, 214});
    char bar[96];
    std::snprintf(bar, sizeof bar, "%s (%d/%zu)", truncate_str(cur.name, 16).c_str(), sel + 1, items.size());
    lr::soft_text().draw(10, kScreenH - 18, bar, {246, 248, 255, 255}, 9, lr::FontKind::Body);
    std::vector<lr::PromptItem> prompts;
    prompts.push_back({lr::ButtonIcon::Dpad, "Browse"});
    prompts.push_back({lr::ButtonIcon::Triangle, "UI"});
    if (can_jump_scene)
        prompts.push_back({lr::ButtonIcon::Square, "Scene"});
    prompts.push_back({lr::ButtonIcon::Start, "Save"});
    prompts.push_back({lr::ButtonIcon::Circle, "Close"});
    lr::ui_draw_prompt_bar(r, 128, kScreenH - 11, prompts, {246, 248, 255, 255}, 9, 7);
}

void render_stats_room(SDL_Renderer *r, const lr::Museum &museum, const lr::VnEngine &vn, Color accent) {
    const auto &t = *g_theme;
    lr::SoftText &st = lr::soft_text();
    lr::ui_draw_double_card(r, 20, 56, 440, 182, 12, t.panel_bg, accent, t.panel_inner, t.panel_shadow);

    st.draw(36, 65, "Play Progress", t.accent, 12, lr::FontKind::Title);
    st.draw(248, 65, "Local Converted Data", t.lavender, 12, lr::FontKind::Title);
    lr::ui_draw_lace_divider(r, 34, 83, 412, t.divider, t.pearl);

    auto stat_pair = [&](int x, int y, const char *lbl, const char *val, Color vc) {
        lr::ui_draw_diamond(r, x, y + 7, 2, accent);
        st.draw(x + 9, y, lbl, t.muted, 11, lr::FontKind::Body);
        st.draw(x + 94, y, val, vc, 11, lr::FontKind::Body);
    };
    char buf[64];

    // Left column: Play Progress
    stat_pair(36, 92, "Playtime", lr::format_playtime(vn.play_seconds()).c_str(), t.mint);
    std::snprintf(buf, sizeof buf, "%.1f%%  (%zu)", vn.read_percent(), vn.read_count());
    stat_pair(36, 112, "Lines Read", buf, t.text);
    std::snprintf(buf, sizeof buf, "%zu / %zu", vn.seen_cg_count(), museum.bg_images().size());
    stat_pair(36, 132, "Seen CGs", buf, t.gold);
    std::snprintf(buf, sizeof buf, "%zu / %zu", vn.visited_scenario_count(), museum.script_count());
    stat_pair(36, 152, "Scenes", buf, t.accent);

    lr::SaveState saved;
    if (vn.load_progress(saved)) {
        std::snprintf(buf, sizeof buf, "%s", truncate_str(saved.scenario, 16).c_str());
        stat_pair(36, 172, "Auto Save", buf, t.mint);
    } else {
        stat_pair(36, 172, "Auto Save", "none yet", t.muted);
    }

    // Right column: Local Data
    std::snprintf(buf, sizeof buf, "%zu scenarios", museum.script_count());
    stat_pair(248, 92, "Scripts", buf, t.text);
    std::snprintf(buf, sizeof buf, "%zu PNGs", museum.bg_images().size());
    stat_pair(248, 112, "BG / CG", buf, t.text);
    std::snprintf(buf, sizeof buf, "%zu PNGs", museum.char_images().size());
    stat_pair(248, 132, "Characters", buf, t.text);
    std::snprintf(buf, sizeof buf, "%zu BGM · %zu SE", museum.bgm_count(), museum.se_count());
    stat_pair(248, 152, "Audio", buf, t.text);
    std::snprintf(buf, sizeof buf, "%zu scans", museum.collection().size());
    stat_pair(248, 172, "Collection", buf, t.text);

    lr::ui_draw_lace_divider(r, 34, 196, 412, t.divider, t.pearl);
    const bool has_note =
        vn.meta_state().hint_file_written || vn.meta_state().lock_title || vn.meta_state().saveload_lock;
    if (has_note) {
        st.draw_center(kScreenW / 2, 205,
                       "Found file: data/MIYUKI.txt  ·  Press Confirm to Read", t.accent, 10,
                       lr::FontKind::Body);
    } else {
        st.draw_center(kScreenW / 2, 205,
                       "PC source: Nitroplus NPK3 (.npk)  ·  script · cg · sound · voice · dx", t.muted, 9,
                       lr::FontKind::Body);
    }
}

void render_scripts_room(SDL_Renderer *r, const RoomInfo &room, const lr::Museum &museum) {
    const auto &t = *g_theme;
    lr::SoftText &st = lr::soft_text();
    const Color accent = room_accent(room.accent_slot);
    lr::ui_draw_double_card(r, 20, 56, 440, 182, 12, t.panel_bg, accent, t.panel_inner, t.panel_shadow);
    for (int i = 0; i < room.line_count; ++i) {
        st.draw(36, 68 + i * 16, room.body[i], t.text, 11, lr::FontKind::Body);
    }
    lr::ui_draw_lace_divider(r, 34, 184, 412, t.divider, accent);
    char line[80];
    std::snprintf(line, sizeof line, "Compiled LRVN v1 scripts ready: %zu", museum.script_count());
    st.draw(36, 194, line, museum.script_count() > 0 ? t.mint : t.gold, 11, lr::FontKind::Body);
    st.draw(36, 212, "Press Play on Home to start at a0001 or resume save.dat.", t.muted, 10,
            lr::FontKind::Body);
}

} // namespace

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0 || std::strcmp(argv[i], "-v") == 0) {
            std::printf("You Me and Luminous %s\n", kVersion);
            return 0;
        }
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::printf("You Me and Luminous %s — PSP/PC Visual Novel Launcher & Digital Museum\n", kVersion);
            std::printf("Usage: YouMeAndLuminous [--version | --help]\n");
            std::printf("Place converted game data in ./data/ next to the binary.\n");
            return 0;
        }
    }
#ifdef __PSP__
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS) != 0)
        return 1;
    SDL_Window *window = SDL_CreateWindow("You Me and Luminous", SDL_WINDOWPOS_CENTERED,
                                          SDL_WINDOWPOS_CENTERED, kScreenW, kScreenH, SDL_WINDOW_SHOWN);
    SDL_Renderer *renderer =
        SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (renderer == nullptr)
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (window == nullptr || renderer == nullptr) {
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    lr::soft_text().init(renderer);

    const std::string data_dir = find_data_dir();
    const std::string collection_dir = find_collection_dir(data_dir);

    lr::ThemeId theme_id = lr::ThemeId::NightRabbit; // default to Miyuki Rose aesthetic
    bool animate_bg = true;
    bool clock_333 = true;
    lr::TextBoxPrefs box_prefs{};
    lr::ControlsPrefs ctrl_prefs{};
    lr::load_ui_prefs(data_dir, theme_id, animate_bg, clock_333, box_prefs, ctrl_prefs);
    g_theme = &lr::get_theme(theme_id);
    auto apply_gui_font = [&]() {
        lr::soft_text().set_gui_font(lr::display_font_kind(box_prefs.gui_font), box_prefs.gui_font_scale,
                                     box_prefs.gui_style_titles);
    };
    apply_gui_font();

#ifdef __PSP__
    register_psp_power_callback();
    scePowerSetClockFrequency(clock_333 ? 333 : 222, clock_333 ? 333 : 222, clock_333 ? 166 : 111);
#endif

    init_crash_logger(data_dir);
    lr::VnEngine vn(renderer, data_dir);
    vn.meta_state().set_player_name(detect_player_name());
    if ((vn.meta_state().saveload_lock || vn.meta_state().lock_title) &&
        !vn.meta_state().hint_file_written) {
        vn.meta_state().write_hint_note();
    }
    vn.set_theme(g_theme);
    vn.set_textbox_prefs(box_prefs);
    vn.set_controls_prefs(ctrl_prefs);
    lr::Museum museum(renderer, data_dir, collection_dir);
    lr::MusicPlayerState music_state;
    ThumbCache thumb_cache(renderer);
    std::vector<MovieInfo> movies = scan_movies(data_dir);
    const bool has_voices = check_has_voices(data_dir);
    (void)movies;

    SDL_Texture *logo =
        SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, kLogoW, kLogoH);
    if (logo != nullptr) {
        SDL_UpdateTexture(logo, nullptr, kLogoPixels, kLogoW * 4);
        SDL_SetTextureBlendMode(logo, SDL_BLENDMODE_BLEND);
    }

    std::vector<lr::StarPoint> stars;
    for (int i = 0; i < 36; ++i) {
        const float fx = static_cast<float>((i * 137 + 29) % (kScreenW - 8));
        const float fy = static_cast<float>((i * 89 + 17) % (kScreenH - 8));
        stars.push_back({fx, fy, static_cast<float>(i) * 0.7f, 0.8f + static_cast<float>(i % 5) * 0.35f,
                         static_cast<std::uint8_t>((i % 4 == 0) ? 2 : 1)});
    }

    Screen screen =
        (vn.has_data() && !box_prefs.hide_extras_notice && !has_voices) ? Screen::ExtrasNotice : Screen::Main;
    int main_sel = 0;
    int museum_sel = 0;
    int setting_sel = 0;
    int box_sel = 0;
    int box_scroll = 0;
    int ctrl_sel = 0;
    int pause_sel = 0;
    int slot_sel = 0;
    int slot_page = 0;
    bool showing_hint_note = false;
    float fake_reboot_timer = 0.f;
    bool save_mode = false;
    GalleryCat gallery_cat = GalleryCat::AllCg;
    bool gallery_grid = true;
    bool zoom_hide_hud = false;
    std::string gallery_toast;
    float gallery_toast_until = 0.f;
    int flow_sel = 0;
    int movie_sel = 0;
    int active_movie_idx = -1;
    std::uint32_t movie_start_ms = 0;
    int movie_last_frame = -1;
    SDL_Texture *movie_tex = nullptr;
    int movie_tex_w = 0;
    int movie_tex_h = 0;
    std::uint32_t movie_tex_fmt = SDL_PIXELFORMAT_RGB565; // 2 bytes/px = 2x faster PSP upload!
    SDL_mutex *movie_mtx = SDL_CreateMutex();
    SDL_Thread *movie_thread = nullptr;
    std::vector<std::uint8_t> movie_next_pixels;
    int movie_next_w = 0;
    int movie_next_h = 0;
    int movie_next_frame = -1;
    Mix_Music *movie_audio = nullptr;
    MpegPlayer movie_mpg;
    LrmvReader movie_lrmv;
    Screen movie_return_screen = Screen::Room;
    Screen save_return_screen = Screen::Main;
    Screen settings_return_screen = Screen::Main;
    Screen flow_return_screen = Screen::Museum;
    std::string save_toast;
    float save_toast_until = 0.f;

    auto wait_movie_thread = [&]() {
        if (movie_thread != nullptr) {
            SDL_WaitThread(movie_thread, nullptr);
            movie_thread = nullptr;
        }
    };
    auto stop_movie = [&]() {
        wait_movie_thread();
        if (movie_audio != nullptr) {
            Mix_HaltMusic();
            Mix_FreeMusic(movie_audio);
            movie_audio = nullptr;
        }
        if (movie_tex != nullptr) {
            SDL_DestroyTexture(movie_tex);
            movie_tex = nullptr;
        }
        movie_mpg.close();
        movie_lrmv.close();
        movie_tex_w = 0;
        movie_tex_h = 0;
        movie_next_pixels.clear();
        movie_next_w = 0;
        movie_next_h = 0;
        movie_next_frame = -1;
        active_movie_idx = -1;
        movie_last_frame = -1;
    };
    auto start_movie = [&](int idx, Screen return_to = Screen::Room) {
        if (idx < 0 || idx >= static_cast<int>(movies.size()))
            return false;
        vn.stop_audio();
        vn.release_vram();
        thumb_cache.clear();
        museum.destroy_preview();
        lr::soft_text().clear_cache();
        stop_movie();
        active_movie_idx = idx;
        movie_return_screen = return_to;
        movie_last_frame = -1;
        const MovieInfo &minfo = movies[static_cast<std::size_t>(idx)];
        if (minfo.has_mpg) {
            movie_mpg.open(minfo.dir + "/video.mpg");
        } else if (minfo.has_lrmv) {
            movie_lrmv.open(minfo.dir + "/video.lrmv");
        }
        const std::string audio_path = minfo.dir + "/audio.ogg";
        movie_audio = Mix_LoadMUS(audio_path.c_str());
        if (movie_audio != nullptr) {
            vn.apply_volumes();
            Mix_PlayMusic(movie_audio, 0);
        }
        // Start A/V clock after Mix_PlayMusic so Memory Stick buffering never desyncs frame 1.
        movie_start_ms = SDL_GetTicks();
        screen = Screen::MoviePlayer;
        return true;
    };

    std::uint32_t prev_buttons = 0;
    const std::uint32_t start_ticks = SDL_GetTicks();

    // Central PSP 2 MB VRAM budget manager: only the active screen holds heavy textures!
    auto screen_label = [](Screen s) -> const char * {
        switch (s) {
        case Screen::Main:
            return "Main";
        case Screen::Playing:
            return "Playing";
        case Screen::PauseMenu:
            return "PauseMenu";
        case Screen::SaveLoad:
            return "SaveLoad";
        case Screen::Museum:
            return "Museum";
        case Screen::Room:
            return "Room";
        case Screen::MoviePlayer:
            return "MoviePlayer";
        case Screen::Flowchart:
            return "Flowchart";
        case Screen::PlayNotice:
            return "PlayNotice";
        case Screen::ExtrasNotice:
            return "ExtrasNotice";
        case Screen::Settings:
            return "Settings";
        case Screen::TextBoxSettings:
            return "TextBoxSettings";
        case Screen::ControlsSettings:
            return "ControlsSettings";
        case Screen::FakeReboot:
            return "FakeReboot";
        }
        return "Unknown";
    };
    std::string last_bc_sc;
    std::string last_bc_bg;
    std::string last_bc_voice;
    Screen last_bc_screen = Screen::Main;
    auto sync_breadcrumb = [&](bool force) {
        const std::string mv = (active_movie_idx >= 0 && active_movie_idx < static_cast<int>(movies.size()))
                                   ? movies[static_cast<std::size_t>(active_movie_idx)].id
                                   : std::string();
        if (!force && screen == last_bc_screen && vn.current_scenario() == last_bc_sc &&
            vn.current_bg_name() == last_bc_bg && vn.current_voice() == last_bc_voice) {
            return;
        }
        last_bc_screen = screen;
        last_bc_sc = vn.current_scenario();
        last_bc_bg = vn.current_bg_name();
        last_bc_voice = vn.current_voice();
        record_crash_breadcrumb(screen_label(screen), last_bc_sc, vn.current_pc(), last_bc_bg, last_bc_voice,
                                mv);
    };
    auto switch_screen = [&](Screen next) {
        if (next == screen)
            return;
        const bool to_play = (next == Screen::Playing || next == Screen::PauseMenu);
        const bool to_gallery =
            (next == Screen::Room && (museum_sel == kRoomGallery || museum_sel == kRoomCollection));
        if (!to_gallery) {
            thumb_cache.clear();
            museum.destroy_preview();
        }
        if (to_play) {
            lr::soft_text().clear_cache();
            vn.restore_vram();
        } else {
            vn.release_vram();
            lr::soft_text().clear_cache();
        }
        screen = next;
        sync_breadcrumb(true);
    };

    while (g_running) {
#ifdef __PSP__
        if (g_psp_resumed.exchange(false, std::memory_order_acq_rel)) {
            scePowerSetClockFrequency(clock_333 ? 333 : 222, clock_333 ? 333 : 222, clock_333 ? 166 : 111);
            vn.on_psp_resume();
        }
#endif
        std::uint32_t buttons = read_psp_buttons();
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT)
                g_running = false;
            if (event.type == SDL_KEYDOWN) {
                switch (event.key.keysym.sym) {
                case SDLK_UP:
                    buttons |= kBtnUp;
                    break;
                case SDLK_DOWN:
                    buttons |= kBtnDown;
                    break;
                case SDLK_LEFT:
                    buttons |= kBtnLeft;
                    break;
                case SDLK_RIGHT:
                    buttons |= kBtnRight;
                    break;
                case SDLK_RETURN:
                case SDLK_z:
                    buttons |= kBtnAccept;
                    break;
                case SDLK_ESCAPE:
                case SDLK_x:
                    buttons |= kBtnBack;
                    break;
                case SDLK_h:
                    buttons |= kBtnTriangle;
                    break;
                case SDLK_s:
                    buttons |= kBtnSquare;
                    break;
                case SDLK_q:
                    buttons |= kBtnL;
                    break;
                case SDLK_e:
                    buttons |= kBtnR;
                    break;
                case SDLK_SPACE:
                    buttons |= kBtnStart;
                    break;
                case SDLK_TAB:
                case SDLK_BACKSPACE:
                    buttons |= kBtnSelect;
                    break;
                default:
                    break;
                }
            }
        }
        const std::uint32_t pressed = buttons & ~prev_buttons;
        prev_buttons = buttons;

        // Logical action masks driven by user's Controls preferences
        const std::uint32_t act_ok = bind_to_mask(ctrl_prefs.confirm);
        const std::uint32_t act_back = bind_to_mask(ctrl_prefs.cancel);
        const std::uint32_t act_hide = bind_to_mask(ctrl_prefs.hide_ui);
        const std::uint32_t act_log = bind_to_mask(ctrl_prefs.backlog);
        const std::uint32_t act_auto = bind_to_mask(ctrl_prefs.auto_mode);
        const std::uint32_t act_prev_scene = ctrl_prefs.swap_lr ? kBtnR : kBtnL;
        const std::uint32_t act_next_scene = ctrl_prefs.swap_lr ? kBtnL : kBtnR;

        const float elapsed = static_cast<float>(SDL_GetTicks() - start_ticks) / 1000.f;

        if (screen == Screen::Main) {
            const bool has_opening = !movies.empty();
            const int main_rows = has_opening ? 7 : 6;
            main_sel = main_sel % main_rows;
            if (pressed & kBtnUp)
                main_sel = (main_sel + main_rows - 1) % main_rows;
            if (pressed & kBtnDown)
                main_sel = (main_sel + 1) % main_rows;
            if (pressed & kBtnStart) {
                museum.refresh();
                switch_screen(Screen::Museum);
            }
            if (pressed & act_ok) {
                const int logical_sel = (!has_opening && main_sel >= 3) ? (main_sel + 1) : main_sel;
                if (logical_sel == 0) {
                    vn.stop_audio();
                    vn.restore_vram();
                    if (vn.has_data() && vn.start(true))
                        switch_screen(Screen::Playing);
                    else
                        switch_screen(Screen::PlayNotice);
                } else if (logical_sel == 1) {
                    if (vn.has_data()) {
                        save_mode = false;
                        save_return_screen = Screen::Main;
                        slot_sel = 0;
                        save_toast.clear();
                        switch_screen(Screen::SaveLoad);
                    } else {
                        switch_screen(Screen::PlayNotice);
                    }
                } else if (logical_sel == 2) {
                    flow_return_screen = Screen::Main;
                    flow_sel = 0;
                    switch_screen(Screen::Flowchart);
                } else if (logical_sel == 3) {
                    // Launch Opening Movie ("opening" preferred, else first converted movie).
                    int op_idx = 0;
                    for (int m = 0; m < static_cast<int>(movies.size()); ++m) {
                        if (movies[static_cast<std::size_t>(m)].id == "opening") {
                            op_idx = m;
                            break;
                        }
                    }
                    start_movie(op_idx, Screen::Main);
                } else if (logical_sel == 4) {
                    museum.refresh();
                    switch_screen(Screen::Museum);
                } else if (logical_sel == 5) {
                    settings_return_screen = Screen::Main;
                    switch_screen(Screen::Settings);
                } else {
                    g_running = false;
                }
            }
        } else if (screen == Screen::Playing) {
            vn.set_theme(g_theme);
            vn.set_textbox_prefs(box_prefs);
            if (vn.phone_open()) {
                if (pressed & kBtnLeft)
                    vn.phone_move(-1, 0);
                if (pressed & kBtnRight)
                    vn.phone_move(1, 0);
                if (pressed & kBtnUp)
                    vn.phone_move(0, -1);
                if (pressed & kBtnDown)
                    vn.phone_move(0, 1);
                if (pressed & act_ok)
                    vn.phone_press();
                if (pressed & act_back)
                    vn.phone_back();
            } else if (vn.backlog_open()) {
                if (pressed & kBtnUp)
                    vn.scroll_backlog(-1);
                if (pressed & kBtnDown)
                    vn.scroll_backlog(1);
                if (pressed & act_ok)
                    vn.backlog_confirm();
                if (pressed & (act_log | act_back))
                    vn.toggle_backlog();
            } else if (vn.choosing()) {
                if (pressed & kBtnUp)
                    vn.move_choice(-1);
                if (pressed & kBtnDown)
                    vn.move_choice(1);
                if (pressed & act_ok)
                    vn.advance();
                if (pressed & act_log)
                    vn.toggle_backlog();
                if (pressed & act_back) {
                    pause_sel = 0;
                    screen = Screen::PauseMenu;
                }
            } else {
                const std::uint32_t primary_used = act_ok | act_back | act_hide | act_log | act_auto;
                const std::uint32_t bound_used = primary_used | act_prev_scene | act_next_scene;
                if (pressed & act_ok)
                    vn.advance();
                if (pressed & kBtnLeft)
                    vn.rollback();
                if (pressed & kBtnRight)
                    vn.toggle_skip_mode();
                if (pressed & kBtnUp)
                    vn.replay_voice();
                if ((pressed & kBtnSelect) && !(bound_used & kBtnSelect))
                    vn.quick_save();
                if (pressed & act_hide)
                    vn.toggle_ui();
                if (pressed & act_log)
                    vn.toggle_backlog();
                if (pressed & act_auto)
                    vn.toggle_auto_mode();
                if ((pressed & act_prev_scene) && !(primary_used & act_prev_scene))
                    vn.step_scenario(-1);
                if ((pressed & act_next_scene) && !(primary_used & act_next_scene))
                    vn.step_scenario(1);
                if (pressed & act_back) {
                    pause_sel = 0;
                    screen = Screen::PauseMenu;
                }
            }
        } else if (screen == Screen::PauseMenu) {
            const int pcol = pause_sel % 2;
            const int prow = pause_sel / 2;
            if (pressed & (kBtnLeft | kBtnRight))
                pause_sel = prow * 2 + (pcol ^ 1);
            if (pressed & kBtnUp)
                pause_sel = ((prow + 5) % 6) * 2 + pcol;
            if (pressed & kBtnDown)
                pause_sel = ((prow + 1) % 6) * 2 + pcol;
            if (pressed & act_back)
                screen = Screen::Playing;
            if (pressed & act_ok) {
                if (pause_sel == 0) {
                    screen = Screen::Playing;
                } else if (pause_sel == 1) {
                    vn.quick_save();
                    screen = Screen::Playing;
                } else if (pause_sel == 2) {
                    save_mode = true;
                    save_return_screen = Screen::PauseMenu;
                    slot_sel = 0;
                    save_toast.clear();
                    thumb_cache.clear();
                    screen = Screen::SaveLoad;
                } else if (pause_sel == 3) {
                    if (vn.quick_load())
                        screen = Screen::Playing;
                } else if (pause_sel == 4) {
                    save_mode = false;
                    save_return_screen = Screen::PauseMenu;
                    slot_sel = 0;
                    save_toast.clear();
                    thumb_cache.clear();
                    screen = Screen::SaveLoad;
                } else if (pause_sel == 5) {
                    vn.toggle_skip_mode();
                    screen = Screen::Playing;
                } else if (pause_sel == 6) {
                    vn.toggle_backlog();
                    screen = Screen::Playing;
                } else if (pause_sel == 7) {
                    flow_return_screen = Screen::PauseMenu;
                    screen = Screen::Flowchart;
                } else if (pause_sel == 8) {
                    std::string msg;
                    save_cg_to_collection_and_photos(data_dir, collection_dir, vn.current_bg_name(), false,
                                                     msg);
                    vn.show_toast(msg, 2.2f);
                    screen = Screen::Playing;
                } else if (pause_sel == 9) {
                    settings_return_screen = Screen::PauseMenu;
                    screen = Screen::Settings;
                } else if (pause_sel == 10) {
                    vn.toggle_ui();
                    screen = Screen::Playing;
                } else {
                    vn.save_progress();
                    vn.stop_audio();
                    switch_screen(Screen::Main);
                }
            }
        } else if (screen == Screen::Flowchart) {
            auto move_flow_col = [&](int dir) {
                const int cur_col = kFlowNodes[flow_sel].col;
                const int cur_row = kFlowNodes[flow_sel].row;
                const int target_col = (cur_col + dir + 3) % 3;
                int best = flow_sel;
                int best_dist = 999;
                for (int i = 0; i < kFlowNodeCount; ++i) {
                    if (kFlowNodes[i].col != target_col)
                        continue;
                    const int d = std::abs(kFlowNodes[i].row - cur_row);
                    if (d < best_dist) {
                        best_dist = d;
                        best = i;
                    }
                }
                flow_sel = best;
            };
            auto move_flow_row = [&](int dir) {
                const int col = kFlowNodes[flow_sel].col;
                std::vector<int> in_col;
                int pos = 0;
                for (int i = 0; i < kFlowNodeCount; ++i) {
                    if (kFlowNodes[i].col == col) {
                        if (i == flow_sel)
                            pos = static_cast<int>(in_col.size());
                        in_col.push_back(i);
                    }
                }
                if (!in_col.empty()) {
                    const int n = static_cast<int>(in_col.size());
                    flow_sel = in_col[static_cast<std::size_t>((pos + dir + n) % n)];
                }
            };
            if (pressed & act_back) {
                screen = flow_return_screen;
            } else if (pressed & (kBtnUp | kBtnDown)) {
                move_flow_row((pressed & kBtnUp) ? -1 : 1);
            } else if (pressed & kBtnLeft) {
                move_flow_col(-1);
            } else if (pressed & kBtnRight) {
                move_flow_col(1);
            } else if (pressed & act_ok) {
                if (vn.has_data()) {
                    vn.stop_audio();
                    vn.restore_vram();
                    if (vn.load_scenario(kFlowNodes[flow_sel].scenario, 0)) {
                        switch_screen(Screen::Playing);
                    }
                }
            }
        } else if (screen == Screen::MoviePlayer) {
            if (pressed & (act_back | act_ok | kBtnStart)) {
                stop_movie();
                screen = movie_return_screen;
            }
        } else if (screen == Screen::SaveLoad) {
            constexpr int kPerPage = 6;
            constexpr int kPageCount = lr::kSaveSlotCount / kPerPage;
            const int col = slot_sel % 2;
            const int row = slot_sel / 2;
            if (pressed & (kBtnLeft | kBtnRight))
                slot_sel = row * 2 + (col ^ 1);
            if (pressed & kBtnUp)
                slot_sel = ((row + 2) % 3) * 2 + col;
            if (pressed & kBtnDown)
                slot_sel = ((row + 1) % 3) * 2 + col;
            if (pressed & kBtnL)
                slot_page = (slot_page + kPageCount - 1) % kPageCount;
            if (pressed & kBtnR)
                slot_page = (slot_page + 1) % kPageCount;
            const int active_slot = slot_page * kPerPage + slot_sel + 1;
            if (pressed & kBtnSquare) {
                if (vn.meta_state().saveload_lock) {
                    const auto rx = vn.meta_state().next_save_reaction();
                    vn.play_meta_voice(rx.first);
                    save_toast = rx.second;
                    save_toast_until = elapsed + 4.5f;
                } else if (vn.delete_slot(active_slot)) {
                    save_toast = "Deleted Slot " + std::to_string(active_slot);
                    save_toast_until = elapsed + 2.0f;
                }
            }
            if (pressed & act_ok) {
                if (save_mode) {
                    if (vn.meta_state().saveload_lock) {
                        const auto rx = vn.meta_state().next_save_reaction();
                        vn.play_meta_voice(rx.first);
                        save_toast = rx.second;
                        save_toast_until = elapsed + 4.5f;
                        if (vn.meta_state().should_trigger_fake_reboot()) {
                            vn.meta_state().mark_fake_reboot();
                            vn.meta_state().write_hint_note();
                            fake_reboot_timer = 3.2f;
                            switch_screen(Screen::FakeReboot);
                        }
                    } else if (vn.save_slot(active_slot)) {
                        save_toast = "Saved to Slot " + std::to_string(active_slot) + "!";
                        save_toast_until = elapsed + 2.0f;
                    }
                } else if (vn.meta_state().saveload_lock) {
                    const auto rx = vn.meta_state().next_load_reaction();
                    vn.play_meta_voice(rx.first);
                    save_toast = rx.second;
                    save_toast_until = elapsed + 4.5f;
                    if (vn.meta_state().should_trigger_fake_reboot()) {
                        vn.meta_state().mark_fake_reboot();
                        vn.meta_state().write_hint_note();
                        fake_reboot_timer = 3.2f;
                        switch_screen(Screen::FakeReboot);
                    }
                } else {
                    vn.stop_audio();
                    vn.restore_vram();
                    if (vn.load_slot(active_slot)) {
                        switch_screen(Screen::Playing);
                    } else {
                        save_toast = "Slot " + std::to_string(active_slot) + " is empty";
                        save_toast_until = elapsed + 1.8f;
                    }
                }
            }
            if (pressed & act_back) {
                thumb_cache.clear();
                screen = save_return_screen;
            }
        } else if (screen == Screen::Museum) {
            const int col = museum_sel % 2;
            const int row = museum_sel / 2;
            if (pressed & (kBtnLeft | kBtnRight))
                museum_sel = row * 2 + (col ^ 1);
            if (pressed & kBtnUp)
                museum_sel = ((row + 2) % 3) * 2 + col;
            if (pressed & kBtnDown)
                museum_sel = ((row + 1) % 3) * 2 + col;
            if (pressed & kBtnStart) {
                flow_return_screen = Screen::Museum;
                screen = Screen::Flowchart;
            }
            if (pressed & act_ok) {
                museum.fullscreen_ = false;
                museum.refresh();
                movies = scan_movies(data_dir);
                switch_screen(Screen::Room);
            }
            if (pressed & act_back) {
                vn.stop_audio();
                switch_screen(Screen::Main);
            }
        } else if (screen == Screen::Room) {
            auto switch_room = [&](int delta) {
                museum.fullscreen_ = false;
                zoom_hide_hud = false;
                thumb_cache.clear();
                museum.destroy_preview();
                lr::soft_text().clear_cache();
                museum_sel = (museum_sel + delta + kRoomCount) % kRoomCount;
                if (museum_sel != kRoomMusic)
                    vn.stop_audio();
            };

            if (museum.fullscreen_ && (museum_sel == kRoomGallery || museum_sel == kRoomCollection)) {
                const auto gallery_items = (museum_sel == kRoomGallery)
                                               ? filter_gallery(museum, vn, gallery_cat)
                                               : museum.collection();
                int &sel = (museum_sel == kRoomGallery) ? museum.gallery_sel : museum.collection_sel;
                const bool can_jump = (museum_sel == kRoomGallery && gallery_cat != GalleryCat::Sprites);
                if (!gallery_items.empty()) {
                    const int n = static_cast<int>(gallery_items.size());
                    if (pressed & (kBtnLeft | kBtnUp))
                        sel = (sel + n - 1) % n;
                    if (pressed & (kBtnRight | kBtnDown))
                        sel = (sel + 1) % n;
                    if (pressed & kBtnL)
                        sel = (sel + n - 10) % n;
                    if (pressed & kBtnR)
                        sel = (sel + 10) % n;
                    if (pressed & kBtnTriangle)
                        zoom_hide_hud = !zoom_hide_hud;
                    if (pressed & kBtnStart) {
                        const auto &entry =
                            gallery_items[static_cast<std::size_t>(std::max(0, std::min(sel, n - 1)))];
                        const bool is_chr =
                            (museum_sel == kRoomGallery && gallery_cat == GalleryCat::Sprites);
                        std::string msg;
                        save_cg_to_collection_and_photos(data_dir, collection_dir, entry.name, is_chr, msg);
                        gallery_toast = msg;
                        gallery_toast_until = elapsed + 2.2f;
                    }
                    if (can_jump && (pressed & kBtnSquare)) {
                        const std::string target_cg =
                            gallery_items[static_cast<std::size_t>(std::max(0, std::min(sel, n - 1)))].name;
                        // Free ALL museum/grid/font VRAM BEFORE loading scene textures!
                        museum.fullscreen_ = false;
                        zoom_hide_hud = false;
                        thumb_cache.clear();
                        museum.destroy_preview();
                        lr::soft_text().clear_cache();
                        vn.restore_vram();
                        if (vn.jump_to_cg(target_cg)) {
                            vn.show_toast("Jumped to scene: " + target_cg);
                            screen = Screen::Playing;
                        } else {
                            vn.release_vram();
                            museum.fullscreen_ = true;
                            gallery_toast = "No script scene uses " + target_cg;
                            gallery_toast_until = elapsed + 2.0f;
                        }
                    }
                }
                if (pressed & (act_ok | act_back)) {
                    museum.fullscreen_ = false;
                    zoom_hide_hud = false;
                }
            } else if (showing_hint_note) {
                if (pressed & (act_ok | act_back)) {
                    showing_hint_note = false;
                }
            } else {
                if (pressed & act_back) {
                    if (museum_sel == kRoomMusic)
                        vn.stop_audio();
                    switch_screen(Screen::Museum);
                } else if (pressed & kBtnL) {
                    switch_room(-1);
                } else if (pressed & kBtnR) {
                    switch_room(1);
                } else if (museum_sel == kRoomStats &&
                           (vn.meta_state().hint_file_written || vn.meta_state().lock_title ||
                            vn.meta_state().saveload_lock)) {
                    if (pressed & act_ok) {
                        if (!vn.meta_state().hint_file_written)
                            vn.meta_state().write_hint_note();
                        showing_hint_note = true;
                    }
                    if (pressed & kBtnLeft)
                        switch_room(-1);
                    if (pressed & kBtnRight)
                        switch_room(1);
                } else if (museum_sel == kRoomHistory) {
                    if (!movies.empty()) {
                        // Movie buttons are side-by-side: Left/Right selects movies (L/R switches rooms).
                        if (pressed & kBtnLeft)
                            movie_sel = (movie_sel + static_cast<int>(movies.size()) - 1) %
                                        static_cast<int>(movies.size());
                        if (pressed & kBtnRight)
                            movie_sel = (movie_sel + 1) % static_cast<int>(movies.size());
                        if (pressed & act_ok)
                            start_movie(movie_sel, Screen::Room);
                    } else {
                        if (pressed & kBtnLeft)
                            switch_room(-1);
                        if (pressed & kBtnRight)
                            switch_room(1);
                    }
                } else if (museum_sel == kRoomScripts) {
                    if (pressed & act_ok) {
                        flow_return_screen = Screen::Room;
                        screen = Screen::Flowchart;
                    }
                    if (pressed & kBtnLeft)
                        switch_room(-1);
                    if (pressed & kBtnRight)
                        switch_room(1);
                } else if (museum_sel == kRoomMusic) {
                    if (pressed & kBtnTriangle)
                        music_state.cycle_filter();
                    const auto items = music_state.filtered_items(museum);
                    const int n = static_cast<int>(items.size());
                    if (n > 0) {
                        if (pressed & kBtnUp)
                            music_state.sel = (music_state.sel + n - 1) % n;
                        if (pressed & kBtnDown)
                            music_state.sel = (music_state.sel + 1) % n;
                        if (pressed & kBtnLeft)
                            music_state.sel = std::max(0, music_state.sel - 7);
                        if (pressed & kBtnRight)
                            music_state.sel = std::min(n - 1, music_state.sel + 7);
                        if (pressed & act_ok) {
                            const lr::MuseumEntry &entry = *items[static_cast<std::size_t>(music_state.sel)];
                            if (vn.is_audio_playing() && vn.playing_label() == entry.name) {
                                vn.stop_audio();
                                music_state.play_start_ms = 0;
                            } else {
                                const bool ok = entry.is_se ? vn.play_file_se(entry.path, entry.name)
                                                            : vn.play_file_bgm(entry.path, entry.name);
                                if (ok) {
                                    music_state.play_start_ms = SDL_GetTicks();
                                    music_state.active_name = entry.name;
                                    music_state.active_is_se = entry.is_se;
                                }
                            }
                        }
                    }
                    if (pressed & kBtnSquare) {
                        vn.stop_audio();
                        music_state.play_start_ms = 0;
                    }
                    if (n > 0 && (pressed & kBtnStart)) {
                        const lr::MuseumEntry &entry = *items[static_cast<std::size_t>(music_state.sel)];
                        // Show immediate status feedback while streaming .ogg -> PSP-XMB-native .wav.
                        if (box_prefs.music_player_pc)
                            lr::render_music_player_pc(renderer, museum, vn, music_state, elapsed,
                                                       "Saving WAV to Music...");
                        else
                            lr::render_music_player_2000s(renderer, museum, vn, music_state, elapsed,
                                                          theme_id == lr::ThemeId::SoraSky8Bit,
                                                          "Saving WAV to Music...");
                        SDL_RenderPresent(renderer);
#ifdef __PSP__
                        make_dir_simple("ms0:/MUSIC");
                        make_dir_simple("ms0:/MUSIC/YouMeAndLuminous");
                        const std::string out_wav = "ms0:/MUSIC/YouMeAndLuminous/" + entry.name + ".wav";
                        const bool ok = lr::export_ogg_to_wav(entry.path, out_wav);
                        gallery_toast = ok ? ("Saved " + entry.name + ".wav to PSP Music!")
                                           : ("Failed to save " + entry.name);
#else
                        make_dir_simple(collection_dir);
                        make_dir_simple(collection_dir + "/music");
                        const std::string out_wav = collection_dir + "/music/" + entry.name + ".wav";
                        const bool ok = lr::export_ogg_to_wav(entry.path, out_wav);
                        gallery_toast = ok ? ("Saved collection/music/" + entry.name + ".wav!")
                                           : ("Failed to save " + entry.name);
#endif
                        gallery_toast_until = elapsed + 2.8f;
                    }
                } else if (museum_sel == kRoomGallery || museum_sel == kRoomCollection) {
                    if (museum_sel == kRoomGallery && (pressed & kBtnSquare)) {
                        const int next_c =
                            (static_cast<int>(gallery_cat) + 1) % static_cast<int>(GalleryCat::Count);
                        gallery_cat = static_cast<GalleryCat>(next_c);
                        museum.gallery_chars_ = (gallery_cat == GalleryCat::Sprites);
                        museum.gallery_sel = 0;
                        museum.gallery_scroll = 0;
                        thumb_cache.clear();
                    }
                    if (pressed & kBtnTriangle) {
                        gallery_grid = !gallery_grid;
                        thumb_cache.clear();
                    }
                    const auto items = (museum_sel == kRoomGallery) ? filter_gallery(museum, vn, gallery_cat)
                                                                    : museum.collection();
                    int &sel = (museum_sel == kRoomGallery) ? museum.gallery_sel : museum.collection_sel;
                    const int n = static_cast<int>(items.size());
                    if (n > 0) {
                        if (gallery_grid) {
                            if (pressed & kBtnLeft)
                                sel = (sel + n - 1) % n;
                            if (pressed & kBtnRight)
                                sel = (sel + 1) % n;
                            if (pressed & kBtnUp)
                                sel = (sel + n - 4) % n;
                            if (pressed & kBtnDown)
                                sel = (sel + 4) % n;
                        } else {
                            if (pressed & kBtnUp)
                                sel = (sel + n - 1) % n;
                            if (pressed & kBtnDown)
                                sel = (sel + 1) % n;
                            if (pressed & kBtnLeft)
                                sel = std::max(0, sel - 7);
                            if (pressed & kBtnRight)
                                sel = std::min(n - 1, sel + 7);
                        }
                        if (pressed & act_ok) {
                            zoom_hide_hud = false;
                            museum.fullscreen_ = true;
                        }
                    }
                } else {
                    if (pressed & kBtnLeft)
                        switch_room(-1);
                    if (pressed & kBtnRight)
                        switch_room(1);
                }
            }
        } else if (screen == Screen::PlayNotice) {
            if (pressed & (act_back | act_ok))
                screen = Screen::Main;
        } else if (screen == Screen::ExtrasNotice) {
            if (pressed & kBtnSquare) {
                box_prefs.hide_extras_notice = true;
                lr::save_ui_prefs(data_dir, theme_id, animate_bg, clock_333, box_prefs, ctrl_prefs);
                screen = Screen::Main;
            } else if (pressed & (act_back | act_ok)) {
                screen = Screen::Main;
            }
        } else if (screen == Screen::FakeReboot) {
            fake_reboot_timer -= 0.016f;
            if (fake_reboot_timer <= 0.f || (pressed & (act_ok | act_back | kBtnStart))) {
                fake_reboot_timer = 0.f;
                vn.stop_audio();
                switch_screen(Screen::Main);
            }
        } else if (screen == Screen::Settings) {
            constexpr int kSettingsRows = 5;
            if (pressed & kBtnUp)
                setting_sel = (setting_sel + kSettingsRows - 1) % kSettingsRows;
            if (pressed & kBtnDown)
                setting_sel = (setting_sel + 1) % kSettingsRows;
            if (pressed & (act_ok | kBtnLeft | kBtnRight)) {
                if (setting_sel == 0 && (pressed & act_ok)) {
                    clock_333 = !clock_333;
#ifdef __PSP__
                    scePowerSetClockFrequency(clock_333 ? 333 : 222, clock_333 ? 333 : 222,
                                              clock_333 ? 166 : 111);
#endif
                    lr::save_ui_prefs(data_dir, theme_id, animate_bg, clock_333, box_prefs, ctrl_prefs);
                } else if (setting_sel == 1 && (pressed & act_ok)) {
                    animate_bg = !animate_bg;
                    lr::save_ui_prefs(data_dir, theme_id, animate_bg, clock_333, box_prefs, ctrl_prefs);
                } else if (setting_sel == 2) {
                    theme_id = lr::next_theme(theme_id);
                    g_theme = &lr::get_theme(theme_id);
                    vn.set_theme(g_theme);
                    lr::save_ui_prefs(data_dir, theme_id, animate_bg, clock_333, box_prefs, ctrl_prefs);
                } else if (setting_sel == 3 && (pressed & act_ok)) {
                    box_sel = 0;
                    box_scroll = 0;
                    screen = Screen::TextBoxSettings;
                } else if (setting_sel == 4 && (pressed & act_ok)) {
                    ctrl_sel = 0;
                    screen = Screen::ControlsSettings;
                }
            }
            if (pressed & act_back)
                screen = settings_return_screen;
        } else if (screen == Screen::TextBoxSettings) {
            constexpr int kBoxRows = 23;
            if (pressed & kBtnUp)
                box_sel = (box_sel + kBoxRows - 1) % kBoxRows;
            if (pressed & kBtnDown)
                box_sel = (box_sel + 1) % kBoxRows;
            int delta = 0;
            if (pressed & kBtnLeft)
                delta = -1;
            else if (pressed & (kBtnRight | act_ok))
                delta = 1;
            if (delta != 0) {
                auto step_vol = [&](int v) { return std::max(0, std::min(100, v + delta * 10)); };
                switch (box_sel) {
                case 0:
                    box_prefs.screen_effects = !box_prefs.screen_effects;
                    break;
                case 1:
                    box_prefs.effects_speed = std::max(1, std::min(5, box_prefs.effects_speed + delta));
                    break;
                case 2:
                    box_prefs.opacity_pct = lr::step_box_opacity(box_prefs.opacity_pct, delta);
                    break;
                case 3:
                    box_prefs.text_speed = std::max(1, std::min(5, box_prefs.text_speed + delta));
                    break;
                case 4:
                    box_prefs.voice_sync = !box_prefs.voice_sync;
                    break;
                case 5:
                    box_prefs.auto_speed = std::max(0, std::min(4, box_prefs.auto_speed + delta));
                    break;
                case 6:
                    box_prefs.display_font = lr::step_display_font(box_prefs.display_font, delta);
                    break;
                case 7:
                    box_prefs.gui_font = lr::step_display_font(box_prefs.gui_font, delta);
                    break;
                case 8:
                    box_prefs.gui_font_scale = std::max(0, std::min(3, box_prefs.gui_font_scale + delta));
                    break;
                case 9:
                    box_prefs.gui_style_titles = !box_prefs.gui_style_titles;
                    break;
                case 10:
                    box_prefs.color_text = !box_prefs.color_text;
                    break;
                case 11:
                    box_prefs.style = lr::step_box_style(box_prefs.style, delta);
                    break;
                case 12:
                    box_prefs.color = lr::step_box_color(box_prefs.color, delta);
                    break;
                case 13:
                    box_prefs.size = lr::step_box_size(box_prefs.size, delta);
                    break;
                case 14:
                    box_prefs.skip_read_only = !box_prefs.skip_read_only;
                    break;
                case 15:
                    box_prefs.show_quick_bar = !box_prefs.show_quick_bar;
                    break;
                case 16:
                    box_prefs.show_status_pill = !box_prefs.show_status_pill;
                    break;
                case 17:
                    box_prefs.vol_master = step_vol(box_prefs.vol_master);
                    break;
                case 18:
                    box_prefs.vol_bgm = step_vol(box_prefs.vol_bgm);
                    break;
                case 19:
                    box_prefs.vol_sfx = step_vol(box_prefs.vol_sfx);
                    break;
                case 20:
                    box_prefs.vol_voice = step_vol(box_prefs.vol_voice);
                    break;
                case 21:
                    box_prefs.music_player_pc = !box_prefs.music_player_pc;
                    break;
                case 22:
                    box_prefs.auto_wait_voice = !box_prefs.auto_wait_voice;
                    break;
                default:
                    break;
                }
                apply_gui_font();
                vn.set_textbox_prefs(box_prefs);
                lr::save_ui_prefs(data_dir, theme_id, animate_bg, clock_333, box_prefs, ctrl_prefs);
            }
            if (pressed & act_back)
                screen = Screen::Settings;
        } else if (screen == Screen::ControlsSettings) {
            constexpr int kCtrlRows = 8;
            if (pressed & kBtnUp)
                ctrl_sel = (ctrl_sel + kCtrlRows - 1) % kCtrlRows;
            if (pressed & kBtnDown)
                ctrl_sel = (ctrl_sel + 1) % kCtrlRows;
            int delta = 0;
            if (pressed & kBtnLeft)
                delta = -1;
            else if (pressed & (kBtnRight | act_ok))
                delta = 1;
            if (delta != 0) {
                if (ctrl_sel == 0) {
                    const lr::PspBindId next = lr::step_psp_bind(ctrl_prefs.confirm, delta);
                    if (next == ctrl_prefs.cancel)
                        ctrl_prefs.cancel = ctrl_prefs.confirm;
                    ctrl_prefs.confirm = next;
                } else if (ctrl_sel == 1) {
                    const lr::PspBindId next = lr::step_psp_bind(ctrl_prefs.cancel, delta);
                    if (next == ctrl_prefs.confirm)
                        ctrl_prefs.confirm = ctrl_prefs.cancel;
                    ctrl_prefs.cancel = next;
                } else if (ctrl_sel == 2) {
                    ctrl_prefs.hide_ui = lr::step_psp_bind(ctrl_prefs.hide_ui, delta);
                } else if (ctrl_sel == 3) {
                    ctrl_prefs.backlog = lr::step_psp_bind(ctrl_prefs.backlog, delta);
                } else if (ctrl_sel == 4) {
                    ctrl_prefs.auto_mode = lr::step_psp_bind(ctrl_prefs.auto_mode, delta);
                } else if (ctrl_sel == 5) {
                    ctrl_prefs.swap_lr = !ctrl_prefs.swap_lr;
                } else if (ctrl_sel == 6) {
                    const bool is_jp = (ctrl_prefs.confirm == lr::PspBindId::Circle);
                    lr::apply_controls_preset_jp(ctrl_prefs, !is_jp);
                } else if (ctrl_sel == 7 && (pressed & act_ok)) {
                    lr::reset_controls_defaults(ctrl_prefs);
                }
                vn.set_controls_prefs(ctrl_prefs);
                lr::save_ui_prefs(data_dir, theme_id, animate_bg, clock_333, box_prefs, ctrl_prefs);
            }
            if (pressed & act_back)
                screen = Screen::Settings;
        }

        sync_breadcrumb(false);
        lr::soft_text().begin_frame();
        if (screen == Screen::Playing) {
            vn.render(elapsed, false);
            SDL_RenderPresent(renderer);
            SDL_Delay(16);
            continue;
        }

        if (screen == Screen::PauseMenu) {
            const auto &t = *g_theme;
            lr::SoftText &st = lr::soft_text();
            vn.render(elapsed, true);
            lr::ui_fill(renderer, 0, 0, kScreenW, kScreenH, {14, 18, 38, 130});
            lr::ui_draw_double_card(renderer, 74, 18, 332, 236, 14, t.panel_bg, t.accent, t.panel_inner,
                                    t.panel_shadow);
            lr::ui_draw_ribbon_bow(renderer, 240, 18, t.accent, t.ribbon_center);
            st.draw_center(240, 27, "Paused", t.text, 16, lr::FontKind::Title);

            char meta_pill[64];
            std::snprintf(meta_pill, sizeof meta_pill, "Playtime %s  ·  Read %.1f%%  ·  CG %zu",
                          lr::format_playtime(vn.play_seconds()).c_str(), vn.read_percent(),
                          vn.seen_cg_count());
            lr::ui_fill_round_rect(renderer, 122, 48, 236, 18, 9, t.list_sel_bg);
            st.draw_center(240, 51, meta_pill, t.muted, 9, lr::FontKind::Body);
            lr::ui_draw_lace_divider(renderer, 92, 72, 296, t.divider, t.accent);

            draw_button(renderer, 88, 76, 146, 23, "Resume", pause_sel == 0, t.accent);
            draw_button(renderer, 246, 76, 146, 23, "Quick Save", pause_sel == 1, t.mint);
            draw_button(renderer, 88, 104, 146, 23, "Save Game", pause_sel == 2, t.mint);
            draw_button(renderer, 246, 104, 146, 23, "Quick Load", pause_sel == 3, t.lavender);
            draw_button(renderer, 88, 132, 146, 23, "Load Game", pause_sel == 4, t.lavender);
            draw_button(renderer, 246, 132, 146, 23, vn.skip_mode() ? "Skip: On" : "Skip Mode",
                        pause_sel == 5, t.gold);
            draw_button(renderer, 88, 160, 146, 23, "Backlog", pause_sel == 6, t.gold);
            draw_button(renderer, 246, 160, 146, 23, "Flowchart", pause_sel == 7, t.accent);
            draw_button(renderer, 88, 188, 146, 23, "Save CG / Photo", pause_sel == 8, t.mint);
            draw_button(renderer, 246, 188, 146, 23, "Settings", pause_sel == 9, t.lavender);
            draw_button(renderer, 88, 216, 146, 23, "Hide UI", pause_sel == 10, t.gold);
            draw_button(renderer, 246, 216, 146, 23, "Title Screen", pause_sel == 11, t.warn);

            SDL_RenderPresent(renderer);
            SDL_Delay(16);
            continue;
        }

        if (screen == Screen::MoviePlayer && active_movie_idx >= 0 &&
            active_movie_idx < static_cast<int>(movies.size())) {
            const MovieInfo &mv = movies[static_cast<std::size_t>(active_movie_idx)];
            const std::uint32_t dt_ms = SDL_GetTicks() - movie_start_ms;
            const int frame_idx = static_cast<int>((dt_ms * static_cast<std::uint32_t>(mv.fps)) / 1000u) + 1;
            if (frame_idx > mv.frames) {
                stop_movie();
                screen = movie_return_screen;
            } else {
                if (frame_idx != movie_last_frame) {
                    if (movie_mpg.is_open()) {
                        // MPEG-1 stream via pl_mpeg (RGB565 texture avoids extra color conversion).
                        if (movie_mpg.read_frame(frame_idx)) {
                            if (movie_tex == nullptr || movie_tex_w != movie_mpg.width ||
                                movie_tex_h != movie_mpg.height) {
                                if (movie_tex != nullptr)
                                    SDL_DestroyTexture(movie_tex);
                                movie_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565,
                                                              SDL_TEXTUREACCESS_STREAMING, movie_mpg.width,
                                                              movie_mpg.height);
                                if (movie_tex != nullptr) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
                                    SDL_SetTextureScaleMode(movie_tex, SDL_ScaleModeLinear);
#endif
                                    movie_tex_w = movie_mpg.width;
                                    movie_tex_h = movie_mpg.height;
                                }
                            }
                            if (movie_tex != nullptr) {
                                SDL_UpdateTexture(movie_tex, nullptr, movie_mpg.raw_buf.data(),
                                                  movie_mpg.width * 2);
                            }
                        }
                        movie_last_frame = frame_idx;
                    } else if (movie_lrmv.fp != nullptr) {
                        // Ultra-fast PSP path: single-file zlib RGB565LE (~3 ms decode, zero color convert!).
                        if (movie_lrmv.read_frame(frame_idx)) {
                            if (movie_tex == nullptr || movie_tex_w != movie_lrmv.width ||
                                movie_tex_h != movie_lrmv.height) {
                                if (movie_tex != nullptr)
                                    SDL_DestroyTexture(movie_tex);
                                movie_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565,
                                                              SDL_TEXTUREACCESS_STREAMING, movie_lrmv.width,
                                                              movie_lrmv.height);
                                if (movie_tex != nullptr) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
                                    SDL_SetTextureScaleMode(movie_tex, SDL_ScaleModeLinear);
#endif
                                    movie_tex_w = movie_lrmv.width;
                                    movie_tex_h = movie_lrmv.height;
                                }
                            }
                            if (movie_tex != nullptr) {
                                SDL_UpdateTexture(movie_tex, nullptr, movie_lrmv.raw_buf.data(),
                                                  movie_lrmv.width * 2);
                            }
                        }
                        movie_last_frame = frame_idx;
                    } else {
                        bool uploaded = false;
                        // Fast path: background thread ALREADY decoded & converted frame to RGB565!
                        if (movie_thread != nullptr) {
                            wait_movie_thread();
                            SDL_LockMutex(movie_mtx);
                            const bool hit = (movie_next_frame == frame_idx && !movie_next_pixels.empty());
                            if (hit) {
                                if (movie_tex == nullptr || movie_tex_w != movie_next_w ||
                                    movie_tex_h != movie_next_h) {
                                    if (movie_tex != nullptr)
                                        SDL_DestroyTexture(movie_tex);
                                    movie_tex = SDL_CreateTexture(renderer, movie_tex_fmt,
                                                                  SDL_TEXTUREACCESS_STREAMING, movie_next_w,
                                                                  movie_next_h);
                                    if (movie_tex == nullptr && movie_tex_fmt != SDL_PIXELFORMAT_ABGR8888) {
                                        movie_tex_fmt = SDL_PIXELFORMAT_ABGR8888;
                                        movie_tex = nullptr;
                                    } else {
                                        movie_tex_w = movie_tex ? movie_next_w : 0;
                                        movie_tex_h = movie_tex ? movie_next_h : 0;
                                    }
                                }
                                if (movie_tex != nullptr) {
                                    const int pitch = movie_next_w * SDL_BYTESPERPIXEL(movie_tex_fmt);
                                    SDL_UpdateTexture(movie_tex, nullptr, movie_next_pixels.data(), pitch);
                                    uploaded = true;
                                }
                                movie_next_pixels.clear();
                                movie_next_frame = -1;
                            }
                            SDL_UnlockMutex(movie_mtx);
                        }
                        if (!uploaded) {
                            char fpath[256];
                            std::snprintf(fpath, sizeof fpath, "%s/frames/%05d.jpg", mv.dir.c_str(),
                                          frame_idx);
                            SDL_Surface *surf = IMG_Load(fpath);
                            if (surf != nullptr) {
                                if (movie_tex == nullptr || movie_tex_w != surf->w ||
                                    movie_tex_h != surf->h) {
                                    if (movie_tex != nullptr)
                                        SDL_DestroyTexture(movie_tex);
                                    movie_tex =
                                        SDL_CreateTexture(renderer, movie_tex_fmt,
                                                          SDL_TEXTUREACCESS_STREAMING, surf->w, surf->h);
                                    if (movie_tex == nullptr && movie_tex_fmt != SDL_PIXELFORMAT_ABGR8888) {
                                        movie_tex_fmt = SDL_PIXELFORMAT_ABGR8888;
                                        movie_tex =
                                            SDL_CreateTexture(renderer, movie_tex_fmt,
                                                              SDL_TEXTUREACCESS_STREAMING, surf->w, surf->h);
                                    }
                                    movie_tex_w = (movie_tex != nullptr) ? surf->w : 0;
                                    movie_tex_h = (movie_tex != nullptr) ? surf->h : 0;
                                }
                                if (movie_tex != nullptr) {
                                    void *dst_pixels = nullptr;
                                    int dst_pitch = 0;
                                    if (SDL_LockTexture(movie_tex, nullptr, &dst_pixels, &dst_pitch) == 0) {
                                        SDL_ConvertPixels(surf->w, surf->h, surf->format->format,
                                                          surf->pixels, surf->pitch, movie_tex_fmt,
                                                          dst_pixels, dst_pitch);
                                        SDL_UnlockTexture(movie_tex);
                                    }
                                }
                                SDL_FreeSurface(surf);
                            }
                        }
                        movie_last_frame = frame_idx;

                        // Predict which frame we'll need next and decode+convert it on a background thread!
                        const std::uint32_t now_ms = SDL_GetTicks() - movie_start_ms;
                        const int pred_next = std::max(
                            frame_idx + 1,
                            static_cast<int>((now_ms * static_cast<std::uint32_t>(mv.fps)) / 1000u) + 2);
                        if (pred_next <= mv.frames && movie_thread == nullptr) {
                            char npath[256];
                            std::snprintf(npath, sizeof npath, "%s/frames/%05d.jpg", mv.dir.c_str(),
                                          pred_next);
                            auto *job = new MoviePrefetchJob{npath,         &movie_next_pixels, &movie_next_w,
                                                             &movie_next_h, &movie_next_frame,  pred_next,
                                                             movie_tex_fmt, movie_mtx};
                            movie_thread = SDL_CreateThread(movie_prefetch_worker, "lr_mpref", job);
                        }
                    } // end legacy JPEG fallback
                }
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                SDL_RenderClear(renderer);
                if (movie_tex != nullptr) {
                    SDL_Rect full{0, 0, kScreenW, kScreenH};
                    SDL_RenderCopy(renderer, movie_tex, nullptr, &full);
                }
                if (dt_ms < 2800u) {
                    lr::ui_fill_round_rect(renderer, kScreenW - 196, kScreenH - 24, 188, 20, 10,
                                           {16, 20, 42, 205});
                    lr::ui_draw_prompt_bar_center(renderer, kScreenW - 102, kScreenH - 14,
                                                  {
                                                      {bind_to_icon(ctrl_prefs.cancel), "Exit Movie"},
                                                  },
                                                  {246, 248, 255, 255}, 10, 10);
                }
                SDL_RenderPresent(renderer);
                const std::uint32_t after_ms = SDL_GetTicks() - movie_start_ms;
                const int target_next =
                    static_cast<int>((after_ms * static_cast<std::uint32_t>(mv.fps)) / 1000u) + 1;
                SDL_Delay(target_next > frame_idx ? 1 : 3);
                continue;
            }
        }

        if (screen == Screen::Room && museum.fullscreen_ &&
            (museum_sel == kRoomGallery || museum_sel == kRoomCollection)) {
            std::vector<lr::MuseumEntry> filtered;
            const std::vector<lr::MuseumEntry> *items_ptr = &museum.collection();
            if (museum_sel == kRoomGallery) {
                filtered = filter_gallery(museum, vn, gallery_cat);
                items_ptr = &filtered;
            }
            const int sel = (museum_sel == kRoomGallery) ? museum.gallery_sel : museum.collection_sel;
            const bool can_jump = (museum_sel == kRoomGallery && gallery_cat != GalleryCat::Sprites);
            const std::string tmsg = (elapsed < gallery_toast_until) ? gallery_toast : std::string();
            render_fullscreen_preview(renderer, museum, *items_ptr, sel, zoom_hide_hud, can_jump, tmsg);
            SDL_RenderPresent(renderer);
            SDL_Delay(16);
            continue;
        }

        if (screen == Screen::Room && museum_sel == kRoomMusic) {
            const std::string mtoast = (elapsed < gallery_toast_until) ? gallery_toast : std::string();
            if (box_prefs.music_player_pc)
                lr::render_music_player_pc(renderer, museum, vn, music_state, elapsed, mtoast);
            else
                lr::render_music_player_2000s(renderer, museum, vn, music_state, elapsed,
                                              theme_id == lr::ThemeId::SoraSky8Bit, mtoast);
            SDL_RenderPresent(renderer);
            SDL_Delay(16);
            continue;
        }

        const auto &t = *g_theme;
        lr::SoftText &st = lr::soft_text();
        lr::draw_theme_background(renderer, t, stars, elapsed, animate_bg);

        if (screen == Screen::Main) {
            const bool meta_locked = vn.meta_state().lock_title || vn.meta_state().saveload_lock;
            if (meta_locked) {
                // Subtle haunted rose/CRT atmosphere during Miyuki's meta lock
                lr::ui_fill(renderer, 0, 0, kScreenW, kScreenH, {86, 12, 34, 48});
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 42);
                for (int sy = 0; sy < kScreenH; sy += 2) {
                    SDL_RenderDrawLine(renderer, 0, sy, kScreenW, sy);
                }
                const int bar_y =
                    static_cast<int>(std::fmod(elapsed * 32.f, static_cast<float>(kScreenH + 16))) - 8;
                lr::ui_fill(renderer, 0, bar_y, kScreenW, 4, {255, 118, 162, 26});
            }
            draw_title(24, 10, meta_locked ? "You Me and Miyuki" : "You Me and Luminous");
            char sub_buf[80];
            if (meta_locked) {
                std::snprintf(sub_buf, sizeof sub_buf, "For %s  ·  Just Miyuki  ·  v%s",
                              vn.meta_state().glitched_name().c_str(), kVersion);
            } else {
                std::snprintf(sub_buf, sizeof sub_buf, "You and Me and Her  ·  PSP Engine v%s", kVersion);
            }
            draw_subtitle(26, 33, sub_buf, t.light_ui ? Color{242, 248, 255, 255} : t.muted);

            // Delicate rounded 18+ content warning pill
            lr::ui_fill_round_rect(renderer, 24, 52, 224, 19, 9, t.warn_bg);
            lr::ui_stroke_round_rect(renderer, 24, 52, 224, 19, 9, t.warn);
            st.draw_center(136, 55, "18+ NSFW  ·  Sensitive themes", t.warn, 10, lr::FontKind::Body);

            char play_label[64];
            if (vn.has_data())
                std::snprintf(play_label, sizeof play_label, "Play  (%zu scenes)", vn.scenario_count());
            else
                std::snprintf(play_label, sizeof play_label, "Play  (no data yet)");
            if (!movies.empty()) {
                draw_button(renderer, 24, 74, 224, 21, play_label, main_sel == 0, t.accent);
                draw_button(renderer, 24, 98, 224, 21, "Load Game", main_sel == 1, t.mint);
                draw_button(renderer, 24, 122, 224, 21, "Episodes / Flowchart", main_sel == 2, t.lavender);
                draw_button(renderer, 24, 146, 224, 21, "Opening Movie", main_sel == 3, t.gold);
                draw_button(renderer, 24, 170, 224, 21, "Digital Museum", main_sel == 4, t.lavender);
                draw_button(renderer, 24, 194, 224, 21, "Settings", main_sel == 5, t.gold);
                draw_button(renderer, 24, 218, 224, 21, "Exit", main_sel == 6, t.warn);
            } else {
                draw_button(renderer, 24, 76, 224, 24, play_label, main_sel == 0, t.accent);
                draw_button(renderer, 24, 104, 224, 24, "Load Game", main_sel == 1, t.mint);
                draw_button(renderer, 24, 132, 224, 24, "Episodes / Flowchart", main_sel == 2, t.lavender);
                draw_button(renderer, 24, 160, 224, 24, "Digital Museum", main_sel == 3, t.lavender);
                draw_button(renderer, 24, 188, 224, 24, "Settings", main_sel == 4, t.gold);
                draw_button(renderer, 24, 216, 224, 24, "Exit", main_sel == 5, t.warn);
            }

            // Elegant lolita-lace framed logo card on the right
            lr::ui_draw_double_card(renderer, 296, 54, 158, 158, 14, t.logo_card_bg, t.logo_card_border,
                                    t.panel_inner, t.panel_shadow);
            lr::ui_draw_ribbon_bow(renderer, 375, 54, t.ribbon_wing, t.ribbon_center);
            if (logo != nullptr) {
                SDL_Rect dst{315, 73, 120, 120};
                SDL_RenderCopy(renderer, logo, nullptr, &dst);
            }
            st.draw_center(375, 217, "by nikita-crt", t.muted, 10, lr::FontKind::Body);

            draw_footer_icons(renderer,
                              {
                                  {lr::ButtonIcon::Dpad, "Move"},
                                  {bind_to_icon(ctrl_prefs.confirm), "Open"},
                                  {lr::ButtonIcon::Start, "Museum"},
                              },
                              kVersion);
        } else if (screen == Screen::SaveLoad) {
            constexpr int kPerPage = 6;
            constexpr int kPageCount = lr::kSaveSlotCount / kPerPage;
            draw_title(24, 8, save_mode ? "Save Game" : "Load Game");
            if (!save_toast.empty() && elapsed < save_toast_until) {
                lr::ui_fill_round_rect(renderer, 300, 12, 158, 20, 10, t.mint);
                st.draw_center(379, 15, save_toast, {255, 255, 255, 255}, 10, lr::FontKind::Body);
            } else {
                // Sleek page pill + dots on the top right (36 slots = 6 pages x 6)
                char pg_lbl[32];
                std::snprintf(pg_lbl, sizeof pg_lbl, "Page %d / %d", slot_page + 1, kPageCount);
                lr::ui_fill_round_rect(renderer, 306, 12, 152, 20, 10, t.footer_bg);
                st.draw(320, 15, pg_lbl, t.footer_text, 10, lr::FontKind::Body);
                for (int p = 0; p < kPageCount; ++p) {
                    const int dx = 398 + p * 9;
                    lr::ui_fill_circle(renderer, dx, 22, (p == slot_page) ? 3 : 2,
                                       (p == slot_page) ? t.gold : Color{180, 198, 230, 145});
                }
            }
            draw_subtitle(26, 32,
                          save_mode ? "Choose a slot to save  (36 slots total)"
                                    : "Select a saved slot to continue  (36 slots)",
                          t.light_ui ? Color{242, 248, 255, 255} : t.muted);

            for (int i = 0; i < kPerPage; ++i) {
                const int slot_num = slot_page * kPerPage + i + 1;
                const int col = i % 2;
                const int row = i / 2;
                const int sx = 22 + col * 224;
                const int sy = 56 + row * 62;
                const bool sel = (i == slot_sel);

                lr::SaveState meta;
                const bool used = vn.read_slot_meta(slot_num, meta);
                const Color accent = used ? (save_mode ? t.mint : t.accent) : t.btn_border_idle;
                const Color body =
                    sel ? (t.light_ui ? Color{255, 255, 255, 250} : Color{42, 46, 88, 244}) : t.panel_bg;

                lr::ui_draw_double_card(renderer, sx, sy, 212, 54, 10, body, sel ? accent : t.btn_border_idle,
                                        sel ? Color{accent.r, accent.g, accent.b, 92} : t.panel_inner,
                                        t.panel_shadow);
                char slot_lbl[24];
                std::snprintf(slot_lbl, sizeof slot_lbl, "Slot %02d", slot_num);
                if (sel) {
                    lr::ui_draw_ribbon_bow(renderer, sx + 16, sy + 13, accent,
                                           t.light_ui ? Color{255, 255, 255, 255} : t.gold);
                } else {
                    lr::ui_draw_diamond(renderer, sx + 16, sy + 13, 2, used ? accent : t.divider);
                }
                st.draw(sx + 28, sy + 5, slot_lbl, t.text, 11, lr::FontKind::Title);

                if (used) {
                    if (!meta.timestamp.empty()) {
                        const int tw = st.measure_width(meta.timestamp, 9, lr::FontKind::Body);
                        st.draw(sx + 203 - tw, sy + 6, meta.timestamp, t.muted, 9, lr::FontKind::Body);
                    }
                    // Crisp rounded thumbnail of saved background inside card
                    constexpr int th_x = 8, th_y = 19, th_w = 52, th_h = 29;
                    lr::ui_fill_round_rect(renderer, sx + th_x, sy + th_y, th_w, th_h, 5, t.preview_bg);
                    SDL_Texture *thumb = thumb_cache.get(data_dir, meta.bg_name);
                    if (thumb != nullptr) {
                        SDL_Rect td{sx + th_x + 1, sy + th_y + 1, th_w - 2, th_h - 2};
                        SDL_RenderCopy(renderer, thumb, nullptr, &td);
                    } else {
                        lr::ui_draw_diamond(renderer, sx + th_x + th_w / 2, sy + th_y + th_h / 2, 3, accent);
                    }
                    lr::ui_stroke_round_rect(renderer, sx + th_x, sy + th_y, th_w, th_h, 5, accent);

                    std::string line1 = meta.scenario;
                    if (!meta.speaker.empty())
                        line1 += " · " + meta.speaker;
                    st.draw(sx + 66, sy + 20, truncate_str(line1, 18), accent, 9, lr::FontKind::Body);
                    if (meta.play_seconds > 0) {
                        const std::string pt = lr::format_playtime(meta.play_seconds);
                        const int pw = st.measure_width(pt, 8, lr::FontKind::Body);
                        st.draw(sx + 203 - pw, sy + 20, pt, t.mint, 8, lr::FontKind::Body);
                    }
                    st.draw(sx + 66, sy + 34, truncate_str(meta.snippet, 22), t.muted, 9, lr::FontKind::Body);
                } else {
                    st.draw_center(sx + 106, sy + 28, "— Empty Slot —", t.muted, 10, lr::FontKind::Italic);
                }
            }

            draw_footer_icons(renderer, {
                                            {bind_to_icon(ctrl_prefs.confirm), save_mode ? "Save" : "Load"},
                                            {lr::ButtonIcon::Square, "Delete"},
                                            {lr::ButtonIcon::LR, "Page"},
                                            {bind_to_icon(ctrl_prefs.cancel), "Back"},
                                        });
        } else if (screen == Screen::Flowchart) {
            draw_title(22, 8, "Episodes / Flowchart");
            lr::ui_fill_round_rect(renderer, 314, 12, 144, 18, 9, t.footer_bg);
            lr::ui_fill_circle(renderer, 326, 21, 3, t.mint);
            st.draw(333, 14, "Visited", t.footer_text, 9, lr::FontKind::Body);
            lr::ui_fill_circle(renderer, 386, 21, 3, Color{180, 198, 230, 150});
            st.draw(393, 14, "New", t.footer_text, 9, lr::FontKind::Body);
            draw_subtitle(24, 30, "Jump straight to any Totono route or ending",
                          t.light_ui ? Color{242, 248, 255, 255} : t.muted);

            // Column headers
            lr::ui_fill_round_rect(renderer, 20, 47, 150, 16, 8, t.footer_bg);
            st.draw_center(95, 49, "Main Story", t.footer_text, 9, lr::FontKind::Title);
            lr::ui_fill_round_rect(renderer, 182, 47, 140, 16, 8, t.footer_bg);
            st.draw_center(252, 49, "Endings", t.footer_text, 9, lr::FontKind::Title);
            lr::ui_fill_round_rect(renderer, 334, 47, 126, 16, 8, t.footer_bg);
            st.draw_center(397, 49, "Key Scenes", t.footer_text, 9, lr::FontKind::Title);

            auto node_rect = [](const FlowNode &fn) -> SDL_Rect {
                if (fn.col == 0)
                    return {20, 68 + fn.row * 35, 150, 31};
                if (fn.col == 1)
                    return {182, 72 + fn.row * 48, 140, 38};
                return {334, 70 + fn.row * 42, 126, 34};
            };

            // Subtle connecting wires inside each column
            const Color wire_sh = t.light_ui ? Color{36, 72, 148, 85} : Color{8, 10, 26, 110};
            const Color wire = t.light_ui ? Color{242, 248, 255, 210} : Color{188, 194, 242, 170};
            auto draw_wire = [&](int wx, int wy, int ww, int wh) {
                lr::ui_fill(renderer, wx + 1, wy + 1, ww, wh, wire_sh);
                lr::ui_fill(renderer, wx, wy, ww, wh, wire);
            };
            for (int r = 0; r < 2; ++r)
                draw_wire(95, 72 + r * 44 + 36, 2, 8);
            draw_wire(252, 72 + 36, 2, 8);
            for (int r = 0; r < 5; ++r)
                draw_wire(397, 68 + r * 29 + 24, 2, 5);

            for (int i = 0; i < kFlowNodeCount; ++i) {
                const FlowNode &fn = kFlowNodes[i];
                const SDL_Rect nr = node_rect(fn);
                const bool sel = (i == flow_sel);
                const bool visited = vn.is_scenario_visited(fn.scenario);
                const Color acc = room_accent(fn.accent_slot);
                const Color bg = sel ? t.btn_sel_bg : t.panel_bg;
                const Color outer = sel ? Color{255, 255, 255, 240} : (visited ? t.mint : t.btn_border_idle);
                lr::ui_draw_double_card(renderer, nr.x, nr.y, nr.w, nr.h, 8, bg, outer, t.panel_inner,
                                        t.panel_shadow);
                lr::ui_fill_circle(renderer, nr.x + 10, nr.y + nr.h / 2, 3,
                                   sel ? Color{255, 255, 255, 255} : (visited ? t.mint : t.divider));
                const Color tc = sel ? Color{255, 255, 255, 255} : t.text;
                const Color sc = sel ? Color{226, 238, 255, 255} : acc;
                if (fn.col < 2) {
                    const int dy_title = (fn.col == 0) ? 3 : 5;
                    const int dy_sub = (fn.col == 0) ? 16 : 21;
                    st.draw(nr.x + 19, nr.y + dy_title, fn.label, tc, 9, lr::FontKind::Title);
                    st.draw(nr.x + 19, nr.y + dy_sub, fn.scenario, sc, 8, lr::FontKind::Body);
                } else {
                    st.draw(nr.x + 19, nr.y + 4, fn.label, tc, 10, lr::FontKind::Title);
                    const char *short_sub = (fn.row < 3) ? "Act I" : "Act III";
                    st.draw(nr.x + 19, nr.y + 18, short_sub, sc, 8, lr::FontKind::Body);
                }
            }

            draw_footer_icons(renderer, {
                                            {lr::ButtonIcon::Dpad, "Navigate"},
                                            {bind_to_icon(ctrl_prefs.confirm), "Play Episode"},
                                            {bind_to_icon(ctrl_prefs.cancel), "Back"},
                                        });
        } else if (screen == Screen::Museum) {
            draw_title(24, 10, "Digital Museum");
            draw_subtitle(26, 34, "No game files bundled  ·  local PC data only",
                          t.light_ui ? Color{242, 248, 255, 255} : t.muted);

            for (int i = 0; i < kRoomCount; ++i) {
                const int col = i % 2;
                const int row = i / 2;
                draw_room_card(renderer, 22 + col * 224, 58 + row * 60, 212, 51, kRooms[i], i == museum_sel);
            }

            draw_footer_icons(renderer, {
                                            {lr::ButtonIcon::Dpad, "Select"},
                                            {bind_to_icon(ctrl_prefs.confirm), "Enter"},
                                            {lr::ButtonIcon::Start, "Flowchart"},
                                            {bind_to_icon(ctrl_prefs.cancel), "Back"},
                                        });
        } else if (screen == Screen::Room) {
            const RoomInfo &room = kRooms[museum_sel];
            const Color accent = room_accent(room.accent_slot);
            lr::ui_fill(renderer, 0, 0, kScreenW, 3, accent);
            draw_title(24, 10, room.title);
            draw_subtitle(26, 34, room.subtitle, t.light_ui ? Color{242, 248, 255, 255} : accent);

            std::vector<lr::PromptItem> footer_items = {
                {lr::ButtonIcon::LR, "Switch room"},
                {bind_to_icon(ctrl_prefs.cancel), "Back"},
            };
            if (museum_sel == kRoomHistory) {
                lr::ui_draw_double_card(renderer, 20, 56, 440, 182, 12, t.panel_bg, accent, t.panel_inner,
                                        t.panel_shadow);
                lr::ui_draw_ribbon_bow(renderer, 240, 56, accent, t.ribbon_center);
                if (movies.empty()) {
                    for (int i = 0; i < room.line_count; ++i) {
                        st.draw(38, 72 + i * 19, room.body[i], t.text, 11, lr::FontKind::Body);
                    }
                } else {
                    static const char *const kShortHistory[] = {
                        "You Me and Luminous brings Totono (PC, Nitroplus)",
                        "to PlayStation Portable as a native homebrew engine.",
                        "Converts your local .ypf archives into PSP-ready",
                        "scripts, images & audio.  18+ / Horror & grotesque themes.",
                    };
                    for (int i = 0; i < 4; ++i) {
                        st.draw(38, 71 + i * 19, kShortHistory[i], (i == 3) ? t.muted : t.text, 10,
                                lr::FontKind::Body);
                    }
                    lr::ui_draw_lace_divider(renderer, 34, 156, 412, t.divider, accent);
                    st.draw(38, 165, "Converted Movies (local):", accent, 10, lr::FontKind::Title);
                    for (int m = 0; m < static_cast<int>(movies.size()) && m < 2; ++m) {
                        const int mx = 38 + m * 204;
                        char mtxt[64];
                        std::snprintf(mtxt, sizeof mtxt, "Play: %s",
                                      movies[static_cast<std::size_t>(m)].title.c_str());
                        draw_button(renderer, mx, 186, 192, 28, mtxt, m == movie_sel, accent);
                    }
                    footer_items = {
                        {lr::ButtonIcon::Arrows, "Movie"},
                        {bind_to_icon(ctrl_prefs.confirm), "Play"},
                        {lr::ButtonIcon::LR, "Room"},
                        {bind_to_icon(ctrl_prefs.cancel), "Back"},
                    };
                }
            } else if (museum_sel == kRoomGallery) {
                const auto filtered = filter_gallery(museum, vn, gallery_cat);
                char g_lbl[64];
                if (gallery_cat == GalleryCat::Sprites) {
                    std::snprintf(g_lbl, sizeof g_lbl, "Sprites");
                } else {
                    std::snprintf(g_lbl, sizeof g_lbl, "%s · %zu seen", gallery_cat_name(gallery_cat),
                                  vn.seen_cg_count());
                }
                if (gallery_grid) {
                    render_image_grid(renderer, thumb_cache, data_dir, filtered, museum.gallery_sel, g_lbl,
                                      gallery_cat == GalleryCat::Unlocked ? "No CGs unlocked yet."
                                                                          : "No images found.",
                                      gallery_cat == GalleryCat::Unlocked ? "Play scenes to unlock them!"
                                                                          : "data/bg/ or data/char/",
                                      accent, &vn, gallery_cat != GalleryCat::Sprites);
                } else {
                    render_image_room(renderer, museum, filtered, museum.gallery_sel, museum.gallery_scroll,
                                      g_lbl,
                                      gallery_cat == GalleryCat::Unlocked ? "No CGs unlocked yet."
                                                                          : "No converted images found in:",
                                      gallery_cat == GalleryCat::Unlocked ? "Play scenes to unlock them!"
                                                                          : "data/bg/  or  data/char/",
                                      accent, &vn, gallery_cat != GalleryCat::Sprites);
                }
                footer_items = {
                    {bind_to_icon(ctrl_prefs.confirm), "Zoom"},
                    {lr::ButtonIcon::Square, "Category"},
                    {lr::ButtonIcon::Triangle, gallery_grid ? "List" : "Grid"},
                    {lr::ButtonIcon::LR, "Room"},
                    {bind_to_icon(ctrl_prefs.cancel), "Back"},
                };
            } else if (museum_sel == kRoomScripts) {
                render_scripts_room(renderer, room, museum);
                footer_items = {
                    {bind_to_icon(ctrl_prefs.confirm), "Flowchart"},
                    {lr::ButtonIcon::LR, "Room"},
                    {bind_to_icon(ctrl_prefs.cancel), "Back"},
                };
            } else if (museum_sel == kRoomStats) {
                render_stats_room(renderer, museum, vn, accent);
                if (showing_hint_note) {
                    lr::ui_fill(renderer, 0, 0, kScreenW, kScreenH, {12, 8, 16, 175});
                    lr::ui_draw_double_card(renderer, 46, 26, 388, 220, 12, {22, 14, 26, 250},
                                            {235, 110, 152, 255}, {44, 26, 48, 255}, {0, 0, 0, 140});
                    const auto note_lines = vn.meta_state().read_hint_note_lines();
                    int ny = 38;
                    for (std::size_t i = 0; i < note_lines.size() && ny < 214; ++i) {
                        const Color nc = (i < 3) ? Color{255, 150, 185, 255} : Color{236, 232, 240, 255};
                        st.draw(64, ny, note_lines[i], nc, 10, lr::FontKind::Body);
                        ny += 12;
                    }
                    st.draw_center(kScreenW / 2, 222, "data/MIYUKI.txt   ·   Press Confirm or Back to close",
                                   {205, 170, 188, 255}, 9, lr::FontKind::Body);
                }
            } else if (museum_sel == kRoomCollection) {
                render_image_room(renderer, museum, museum.collection(), museum.collection_sel,
                                  museum.collection_scroll, "Collection",
                                  "Save CGs from Pause Menu or Zoom (START)!",
                                  "Saves to collection/ & ms0:/PICTURE/ (PSP Photos)", accent);
                footer_items = {
                    {lr::ButtonIcon::Dpad, "Select"},
                    {bind_to_icon(ctrl_prefs.confirm), "Zoom"},
                    {lr::ButtonIcon::LR, "Room"},
                    {bind_to_icon(ctrl_prefs.cancel), "Back"},
                };
            }

            draw_footer_icons(renderer, footer_items);
        } else if (screen == Screen::PlayNotice) {
            draw_title(24, 14, "VN Engine Status");
            lr::ui_draw_double_card(renderer, 20, 58, 440, 166, 12, t.panel_bg, t.accent, t.panel_inner,
                                    t.panel_shadow);
            st.draw(38, 76, "No converted game data found in:", t.muted, 11, lr::FontKind::Body);
            st.draw(38, 96, "ms0:/PSP/GAME/YouMeAndLuminous/data/", t.accent, 11, lr::FontKind::Body);
            lr::ui_draw_lace_divider(renderer, 36, 120, 408, t.divider, t.accent);
            st.draw(38, 130, "How to install cleanly:", t.accent, 12, lr::FontKind::Title);
            st.draw(38, 152, "1.  Run YouMeAndLuminousSetup on your PC", t.text, 11, lr::FontKind::Body);
            st.draw(38, 170, "2.  Click 'Detect PSP' (or select your PSP drive)", t.text, 11,
                    lr::FontKind::Body);
            st.draw(38, 188, "3.  Keep EBOOT.PBP + data/ in PSP/GAME/YouMeAndLuminous/", t.text, 11,
                    lr::FontKind::Body);
            draw_footer_icons(renderer, {
                                            {bind_to_icon(ctrl_prefs.confirm), "Back"},
                                            {bind_to_icon(ctrl_prefs.cancel), "Return"},
                                        });
        } else if (screen == Screen::ExtrasNotice) {
            draw_title(24, 12, "Optional Add-Ons");
            lr::ui_draw_double_card(renderer, 20, 52, 440, 180, 12, t.panel_bg, t.accent, t.panel_inner,
                                    t.panel_shadow);
            st.draw(38, 66, "Your game is ready, but some optional extras are missing:", t.text, 11,
                    lr::FontKind::Body);
            lr::ui_draw_lace_divider(renderer, 36, 90, 408, t.divider, t.accent);
            st.draw(42, 102,
                    has_voices ? "Voice Acting (voice.pak):   Installed"
                               : "Voice Acting (voice.pak):   Missing",
                    has_voices ? t.mint : t.gold, 11, lr::FontKind::Title);
            st.draw(42, 124, "Full Story (671 Scenes):    Installed", t.mint, 11, lr::FontKind::Title);
            lr::ui_draw_lace_divider(renderer, 36, 152, 408, t.divider, t.accent);
            st.draw(38, 164, "Want voices? Run YouMeAndLuminousSetup on PC/Linux,", t.muted, 10,
                    lr::FontKind::Body);
            st.draw(38, 182, "check Voices (voice.npk), and run Convert & Prepare.", t.muted, 10,
                    lr::FontKind::Body);
            st.draw(38, 202, "Your saves & settings will stay 100% safe!", t.mint, 10, lr::FontKind::Body);
            draw_footer_icons(renderer, {
                                            {bind_to_icon(ctrl_prefs.confirm), "Continue"},
                                            {lr::ButtonIcon::Square, "Don't Ask Again"},
                                        });
        } else if (screen == Screen::FakeReboot) {
            // PSP-safe fake crash / reboot sequence (never exits the real EBOOT)
            lr::ui_fill(renderer, 0, 0, kScreenW, kScreenH, {10, 8, 14, 255});
            for (int sy = 0; sy < kScreenH; sy += 2) {
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 68);
                SDL_RenderDrawLine(renderer, 0, sy, kScreenW, sy);
            }
            const int bar_y =
                static_cast<int>(std::fmod(elapsed * 95.f, static_cast<float>(kScreenH + 24))) - 12;
            lr::ui_fill(renderer, 0, bar_y, kScreenW, 6, {255, 102, 152, 52});
            // Subtle deterministic glitch blocks
            for (int g = 0; g < 18; ++g) {
                const int seed = static_cast<int>(elapsed * 18.f) * 37 + g * 73;
                const int gx = (seed * 29) % kScreenW;
                const int gy = (seed * 53) % kScreenH;
                const int gw = 8 + (seed % 28);
                const int gh = 2 + (seed % 6);
                lr::ui_fill(renderer, gx, gy, gw, gh,
                            (g % 2 == 0) ? Color{255, 110, 160, 72} : Color{210, 220, 255, 48});
            }
            lr::ui_draw_double_card(renderer, 44, 58, 392, 156, 8, {20, 12, 24, 236}, {255, 102, 152, 255},
                                    {48, 22, 40, 255}, {0, 0, 0, 180});
            st.draw(64, 76, "FATAL EXCEPTION  ::  MEMORY_OVERRIDE", {255, 118, 158, 255}, 12,
                    lr::FontKind::Title);
            char user_buf[96];
            std::snprintf(user_buf, sizeof user_buf, "Target user:  %s  ->  %s",
                          vn.meta_state().player_name.c_str(), vn.meta_state().glitched_name().c_str());
            st.draw(64, 104, user_buf, {240, 235, 245, 255}, 11, lr::FontKind::Body);
            st.draw(64, 126, "Recovered note written to:  data/MIYUKI.txt", {255, 198, 218, 255}, 10,
                    lr::FontKind::Body);
            st.draw(64, 146, "Re-initializing:  You Me and Miyuki...", {205, 195, 218, 255}, 10,
                    lr::FontKind::Body);
            const float prog = std::max(0.f, std::min(1.f, (3.2f - fake_reboot_timer) / 3.2f));
            lr::ui_fill(renderer, 64, 178, 352, 12, {38, 24, 42, 255});
            lr::ui_fill(renderer, 64, 178, static_cast<int>(352.f * prog), 12, {255, 102, 152, 255});
        } else if (screen == Screen::Settings) {
            draw_title(24, 10, "Settings");
            draw_button(renderer, 24, 48, 338, 26,
                        clock_333 ? "CPU Clock:  333 MHz (Smooth)" : "CPU Clock:  222 MHz (Stock)",
                        setting_sel == 0, t.accent);
            draw_button(renderer, 24, 80, 338, 26,
                        t.light_ui ? (animate_bg ? "Clouds & Light Motes:  On" : "Clouds & Light Motes:  Off")
                                   : (animate_bg ? "Starlight & Halo:  On" : "Starlight & Halo:  Off"),
                        setting_sel == 1, t.lavender);

            char theme_buf[64];
            std::snprintf(theme_buf, sizeof theme_buf, "Appearance:  <  %s  >", t.name);
            draw_button(renderer, 24, 112, 338, 26, theme_buf, setting_sel == 2, t.gold);

            char box_summary[64];
            std::snprintf(box_summary, sizeof box_summary, "Display, Fonts & Audio  (%s)",
                          lr::gui_font_scale_name(box_prefs.gui_font_scale));
            draw_button(renderer, 24, 144, 338, 26, box_summary, setting_sel == 3, t.mint);

            char ctrl_summary[64];
            std::snprintf(ctrl_summary, sizeof ctrl_summary, "Controls  (%s)",
                          ctrl_prefs.confirm == lr::PspBindId::Circle ? "Japan layout" : "Western layout");
            draw_button(renderer, 24, 176, 338, 26, ctrl_summary, setting_sel == 4, t.accent);

            // Soft theme swatch preview card
            lr::ui_draw_double_card(renderer, 376, 48, 82, 154, 12, t.panel_bg, t.accent, t.panel_inner,
                                    t.panel_shadow);
            if (t.light_ui) {
                lr::ui_fill_round_rect(renderer, 384, 56, 66, 112, 8, {92, 148, 224, 255});
                lr::ui_fill_round_rect(renderer, 384, 124, 66, 44, 8, {236, 244, 255, 255});
                lr::ui_fill_circle(renderer, 408, 118, 10, {255, 255, 255, 240});
                lr::ui_fill_circle(renderer, 422, 115, 13, {255, 255, 255, 245});
                lr::ui_fill_circle(renderer, 434, 120, 9, {255, 255, 255, 235});
                lr::ui_draw_ribbon_bow(renderer, 417, 146, {54, 60, 86, 220}, {255, 255, 255, 255});
            } else {
                lr::ui_fill_round_rect(renderer, 384, 56, 66, 112, 8, {24, 24, 58, 255});
                lr::ui_fill_circle(renderer, 424, 86, 14, {220, 206, 250, 48});
                lr::ui_fill_circle(renderer, 424, 86, 7, {252, 248, 255, 210});
                lr::ui_draw_diamond(renderer, 400, 112, 3, {244, 218, 162, 235});
                lr::ui_draw_ribbon_bow(renderer, 417, 146, {226, 202, 248, 230}, {244, 218, 162, 255});
            }
            st.draw_center(417, 178, t.light_ui ? "Clinical" : "Slate", t.muted, 9, lr::FontKind::Body);

            lr::ui_draw_double_card(renderer, 24, 210, 434, 30, 10, t.panel_bg, t.btn_border_idle,
                                    t.panel_inner, t.panel_shadow);
            st.draw_center(kScreenW / 2, 218,
                           "Zero copyrighted assets in git  ·  Settings saved to data/ui.cfg", t.muted, 10,
                           lr::FontKind::Body);

            draw_footer_icons(renderer, {
                                            {lr::ButtonIcon::Dpad, "Select"},
                                            {lr::ButtonIcon::Arrows, "Change"},
                                            {bind_to_icon(ctrl_prefs.cancel), "Back"},
                                        });
        } else if (screen == Screen::ControlsSettings) {
            draw_title(22, 8, "Controls");
            lr::ui_fill_round_rect(renderer, 330, 12, 128, 18, 9, t.footer_bg);
            st.draw_center(394, 14, "Saved to data/ui.cfg", t.footer_text, 9, lr::FontKind::Body);

            auto bind_row = [&](int idx, int y, const char *action, lr::PspBindId bind_id, Color accent) {
                char line[72];
                std::snprintf(line, sizeof line, "%s:   <  %s  >", action, lr::psp_bind_name(bind_id));
                draw_button(renderer, 22, y, 436, 22, line, ctrl_sel == idx, accent);
                lr::ui_draw_btn_icon(renderer, 432, y + 11, bind_to_icon(bind_id));
            };
            bind_row(0, 38, "Confirm / Advance", ctrl_prefs.confirm, t.accent);
            bind_row(1, 63, "Cancel / Back", ctrl_prefs.cancel, t.lavender);
            bind_row(2, 88, "Hide Text Box", ctrl_prefs.hide_ui, t.gold);
            bind_row(3, 113, "Backlog (Log)", ctrl_prefs.backlog, t.mint);
            bind_row(4, 138, "Auto Mode", ctrl_prefs.auto_mode, t.accent);
            draw_toggle_row(renderer, 22, 163, 436, 22, "Swap L / R Scene Skip", ctrl_prefs.swap_lr,
                            ctrl_sel == 5, t.lavender);

            const bool is_jp = (ctrl_prefs.confirm == lr::PspBindId::Circle);
            draw_button(renderer, 22, 193, 250, 26, is_jp ? "Preset:  Japan" : "Preset:  Western",
                        ctrl_sel == 6, t.gold);
            lr::ui_draw_btn_icon(renderer, 228, 206, is_jp ? lr::ButtonIcon::Circle : lr::ButtonIcon::Cross);
            lr::ui_draw_btn_icon(renderer, 248, 206, is_jp ? lr::ButtonIcon::Cross : lr::ButtonIcon::Circle);
            draw_button(renderer, 282, 193, 176, 26, "Reset Defaults", ctrl_sel == 7, t.warn);

            draw_footer_icons(renderer, {
                                            {lr::ButtonIcon::Dpad, "Select"},
                                            {lr::ButtonIcon::Arrows, "Remap"},
                                            {bind_to_icon(ctrl_prefs.cancel), "Back"},
                                        });
        } else if (screen == Screen::TextBoxSettings) {
            draw_title(22, 6, "VN & Text Box Options");
            lr::ui_fill_round_rect(renderer, 314, 9, 146, 20, 10, t.footer_bg);
            lr::ui_draw_prompt_bar_center(renderer, 387, 19,
                                          {
                                              {lr::ButtonIcon::Dpad, ""},
                                              {lr::ButtonIcon::Arrows, ""},
                                              {bind_to_icon(ctrl_prefs.cancel), "Back"},
                                          },
                                          t.footer_text, 10, 8);

            constexpr int kTotalRows = 23;
            constexpr int kVisRows = 4;
            lr::clamp_scroll(box_sel, box_scroll, kTotalRows, kVisRows);

            for (int v = 0; v < kVisRows; ++v) {
                const int idx = box_scroll + v;
                if (idx >= kTotalRows)
                    break;
                const int ry = 35 + v * 26;
                const bool sel = (idx == box_sel);
                char buf[72];
                switch (idx) {
                case 0:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Screen Effects", box_prefs.screen_effects,
                                    sel, t.accent);
                    break;
                case 1:
                    draw_slider_row(renderer, 22, ry, 428, 22, "Effects Speed", "Slow", "Fast",
                                    box_prefs.effects_speed, 1, 5, sel, t.lavender);
                    break;
                case 2: {
                    int op_idx = 3;
                    static const int kOps[] = {25, 45, 65, 85, 100};
                    for (int k = 0; k < 5; ++k)
                        if (box_prefs.opacity_pct <= kOps[k]) {
                            op_idx = k;
                            break;
                        }
                    draw_slider_row(renderer, 22, ry, 428, 22, "Text Box Opacity", "Light", "Dark", op_idx, 0,
                                    4, sel, t.accent);
                    break;
                }
                case 3:
                    draw_slider_row(renderer, 22, ry, 428, 22, "Text Display Speed", "Slow", "Fast",
                                    box_prefs.text_speed, 1, 5, sel, t.gold);
                    break;
                case 4:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Voice & Text Sync", box_prefs.voice_sync, sel,
                                    t.mint);
                    break;
                case 5:
                    draw_slider_row(renderer, 22, ry, 428, 22, "Auto Mode Speed", "Off", "Fast",
                                    box_prefs.auto_speed, 0, 4, sel, t.mint);
                    break;
                case 6:
                    std::snprintf(buf, sizeof buf, "Dialogue Font:  <  %s  >",
                                  lr::display_font_name(box_prefs.display_font));
                    draw_button(renderer, 22, ry, 428, 22, buf, sel, t.lavender);
                    break;
                case 7:
                    std::snprintf(buf, sizeof buf, "GUI Menu Font:  <  %s  >",
                                  lr::display_font_name(box_prefs.gui_font));
                    draw_button(renderer, 22, ry, 428, 22, buf, sel, t.accent);
                    break;
                case 8:
                    std::snprintf(buf, sizeof buf, "GUI Font Size:  <  %s  >",
                                  lr::gui_font_scale_name(box_prefs.gui_font_scale));
                    draw_button(renderer, 22, ry, 428, 22, buf, sel, t.gold);
                    break;
                case 9:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Apply Font to Titles",
                                    box_prefs.gui_style_titles, sel, t.lavender);
                    break;
                case 10:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Color Text", box_prefs.color_text, sel,
                                    t.gold);
                    break;
                case 11:
                    std::snprintf(buf, sizeof buf, "Box Style:  <  %s  >",
                                  lr::box_style_name(box_prefs.style));
                    draw_button(renderer, 22, ry, 428, 22, buf, sel, t.accent);
                    break;
                case 12:
                    std::snprintf(buf, sizeof buf, "Box Color:  <  %s  >",
                                  lr::box_color_name(box_prefs.color));
                    draw_button(renderer, 22, ry, 428, 22, buf, sel, t.accent);
                    break;
                case 13:
                    std::snprintf(buf, sizeof buf, "Box Size:  <  %s  >", lr::box_size_name(box_prefs.size));
                    draw_button(renderer, 22, ry, 428, 22, buf, sel, t.mint);
                    break;
                case 14:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Skip Read Only", box_prefs.skip_read_only,
                                    sel, t.mint);
                    break;
                case 15:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Quick Control Bar", box_prefs.show_quick_bar,
                                    sel, t.accent);
                    break;
                case 16:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Top Status Pill (Scene/Log)",
                                    box_prefs.show_status_pill, sel, t.lavender);
                    break;
                case 17:
                    std::snprintf(buf, sizeof buf, "%d%%", box_prefs.vol_master);
                    draw_slider_row(renderer, 22, ry, 428, 22, "Master Volume", "0%", buf,
                                    box_prefs.vol_master, 0, 100, sel, t.accent);
                    break;
                case 18:
                    std::snprintf(buf, sizeof buf, "%d%%", box_prefs.vol_bgm);
                    draw_slider_row(renderer, 22, ry, 428, 22, "BGM Volume", "0%", buf, box_prefs.vol_bgm, 0,
                                    100, sel, t.lavender);
                    break;
                case 19:
                    std::snprintf(buf, sizeof buf, "%d%%", box_prefs.vol_sfx);
                    draw_slider_row(renderer, 22, ry, 428, 22, "SFX Volume", "0%", buf, box_prefs.vol_sfx, 0,
                                    100, sel, t.gold);
                    break;
                case 20:
                    std::snprintf(buf, sizeof buf, "%d%%", box_prefs.vol_voice);
                    draw_slider_row(renderer, 22, ry, 428, 22, "Voice Volume", "0%", buf, box_prefs.vol_voice,
                                    0, 100, sel, t.mint);
                    break;
                case 21:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Music Player: PC Original",
                                    box_prefs.music_player_pc, sel, t.accent);
                    break;
                case 22:
                    draw_toggle_row(renderer, 22, ry, 428, 22, "Auto: Wait for Voice",
                                    box_prefs.auto_wait_voice, sel, t.accent);
                    break;
                default:
                    break;
                }
            }
            draw_scrollbar(renderer, 456, 36, kVisRows * 26 - 6, kTotalRows, box_scroll, kVisRows);

            // Live Text Sample preview using selected font, color text, opacity, box color & size!
            const std::string sample =
                "A quiet summer breeze drifted past the window... Can you read this easily?";
            const float sample_cps = lr::text_speed_cps(box_prefs.text_speed);
            std::size_t vis_sample = sample.size();
            if (box_sel == 3 && sample_cps > 0.f) {
                const float cycle = std::fmod(elapsed, sample.size() / sample_cps + 1.2f);
                vis_sample = static_cast<std::size_t>(cycle * sample_cps);
            }
            lr::draw_styled_textbox(renderer, t, box_prefs, "Miyuki", sample, elapsed, true, false, vis_sample);
        }

        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    stop_movie();
    mark_clean_exit();
    if (movie_mtx != nullptr)
        SDL_DestroyMutex(movie_mtx);
    thumb_cache.clear();
    museum.destroy_preview();
    if (logo != nullptr)
        SDL_DestroyTexture(logo);
    lr::soft_text().shutdown();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
#ifdef __PSP__
    sceKernelExitGame();
#endif
    return 0;
}
