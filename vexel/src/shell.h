#pragma once
#include "pch.h"
#include "art.h"
#include "library.h"
#include "ui.h"

namespace vexel::shell {

enum class Page { Home = 0, Library, Themes, Settings, Count };

enum class Overlay {
    None,
    Options,    // X on a game
    Info,       // Y on a game
    ArtPicker,
    GameSettings,
    Folders,
    QuickMenu,  // in-game menu
    Message,
};

struct Toast {
    std::string text;
    double until;
};

struct MenuItem {
    std::string label;
    std::string value;
    std::function<void()> on_a;
    std::function<void(int dir)> on_lr; // left/right changes value
    bool enabled = true;
};

struct State {
    // Boot
    bool booting = true;
    double boot_start = 0;

    // Navigation
    Page page = Page::Home;
    float page_anim = 0.f;      // animated page index
    int view = 0;               // 0 = page, 1.. = open LiveArea index+1
    float view_anim = 0.f;
    std::vector<GamePtr> open_live;

    // Home bubbles
    int home_sel = 0;
    int home_page = 0;
    float home_scroll = 0.f;

    // Library
    int lib_sel = 0;
    int lib_filter = 0;    // 0 all, 1 favorites, 2 recent, 3 homebrew
    int lib_sort = 0;      // SortMode
    float lib_scroll = 0.f;
    bool lib_on_chips = false;
    int lib_chip = 0;

    // Themes
    int theme_sel = 0;

    // Settings
    int set_cat = 0;
    int set_item = 0;
    float set_scroll = 0.f;

    // Overlays
    Overlay overlay = Overlay::None;
    float overlay_anim = 0.f;
    GamePtr target;        // game the overlay is about
    int ov_sel = 0;
    float ov_scroll = 0.f;
    std::string message_title, message_body;
    std::function<void()> message_ok;

    // Art picker
    int ap_stage = 0; // 0 match list, 1 candidates
    int ap_kind = 0;  // 0 cover, 1 banner
    std::vector<art::Match> ap_matches;
    std::vector<art::Candidate> ap_cands;
    bool ap_loading = false;
    int ap_match_id = 0;

    // Toasts
    std::vector<Toast> toasts;

    // Gate launch animation
    float gate_zoom = 0.f;
    bool launching = false;

    uint64_t seen_generation = 0;
    std::vector<GamePtr> home_list; // current bubble order
};

State &state();
void init();
void frame(float dt);
void toast(const std::string &text, double seconds = 3.0);
void post_ui(std::function<void()> fn); // run on the UI thread next frame (thread safe)
void message(const std::string &title, const std::string &body, std::function<void()> ok = nullptr);
void open_overlay(Overlay o, GamePtr target = nullptr);
void close_overlay();
void open_livearea(const GamePtr &g);
void launch(const GamePtr &g);
std::string fmt_playtime(uint64_t seconds);
const char *state_label(const Game &g);

// Screens (screens_*.cpp)
void draw_home(ImDrawList *dl, float dt, bool focused, float alpha_);
void draw_livearea(ImDrawList *dl, float dt, const GamePtr &g, bool focused, float alpha_);
void draw_library(ImDrawList *dl, float dt, bool focused, float alpha_);
void draw_themes(ImDrawList *dl, float dt, bool focused, float alpha_);
void draw_settings(ImDrawList *dl, float dt, bool focused, float alpha_);
void draw_overlay(ImDrawList *dl, float dt);
void draw_menu_list(ImDrawList *dl, ImVec2 pos, float width, std::vector<MenuItem> &items, int &sel, bool focused, float item_h = 64.f);
void draw_top_bar(ImDrawList *dl, float dt);
void draw_boot(ImDrawList *dl, float dt);

// Constants in design pixels (1920x1080)
constexpr float kTopBar = 96.f;
constexpr float kHintBar = 72.f;
void draw_hints(ImDrawList *dl, std::initializer_list<std::pair<const char *, std::string>> hints);

} // namespace vexel::shell
