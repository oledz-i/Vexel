#include "shell.h"
#include "audio.h"
#include "background.h"
#include "emu.h"
#include "fsutil.h"
#include "input.h"
#include "settings.h"
#include "text_input.h"
#include "themes.h"

#include <set>

using namespace vexel::input;

namespace vexel::shell {

static State g_state;
State &state() { return g_state; }

void toast(const std::string &text, double seconds) {
    g_state.toasts.push_back({text, ui::now() + seconds});
    if (g_state.toasts.size() > 4)
        g_state.toasts.erase(g_state.toasts.begin());
}

static std::mutex g_post_mutex;
static std::vector<std::function<void()>> g_posted;

void post_ui(std::function<void()> fn) {
    std::lock_guard<std::mutex> l(g_post_mutex);
    g_posted.push_back(std::move(fn));
}

void message(const std::string &title, const std::string &body, std::function<void()> ok) {
    g_state.message_title = title;
    g_state.message_body = body;
    g_state.message_ok = std::move(ok);
    open_overlay(Overlay::Message, g_state.target);
}

void open_overlay(Overlay o, GamePtr target) {
    g_state.overlay = o;
    g_state.target = target;
    g_state.ov_sel = 0;
    g_state.ov_scroll = 0;
    g_state.overlay_anim = 0.f;
    if (o == Overlay::ArtPicker) {
        g_state.ap_stage = 0;
        g_state.ap_kind = 0;
        g_state.ap_matches.clear();
        g_state.ap_cands.clear();
        g_state.ap_loading = false;
    }
    audio::play_sfx(Sfx::Open);
}

void close_overlay() {
    g_state.overlay = Overlay::None;
    audio::play_sfx(Sfx::Back);
}

void open_livearea(const GamePtr &g) {
    if (!g)
        return;
    library().ensure_livearea(g);
    auto &ol = g_state.open_live;
    auto it = std::find(ol.begin(), ol.end(), g);
    if (it == ol.end()) {
        ol.insert(ol.begin(), g); // newest next to Home, like a real Vita
        if (ol.size() > 6)
            ol.pop_back();
        it = ol.begin();
    }
    g_state.view = (int)(it - ol.begin()) + 1;
    audio::play_sfx(Sfx::Open);
}

void launch(const GamePtr &g) {
    if (!g)
        return;
    if (g->state == GameState::Installing || g->state == GameState::NeedsInstall) {
        toast(g->title + " is still installing");
        audio::play_sfx(Sfx::Error);
        return;
    }
    std::string err;
    if (!emu::boot(g, err)) {
        audio::play_sfx(Sfx::Error);
        message("Can't start " + g->title, err);
        return;
    }
    audio::set_menu_active(false);
}

std::string fmt_playtime(uint64_t s) {
    if (s == 0)
        return "Not played yet";
    if (s < 60)
        return "Played under a minute";
    if (s < 3600)
        return "Played " + std::to_string(s / 60) + " min";
    char buf[48];
    snprintf(buf, sizeof(buf), "Played %.1f h", s / 3600.0);
    return buf;
}

const char *state_label(const Game &g) {
    switch (g.state) {
    case GameState::Ready: return g.homebrew ? "Homebrew" : "Ready";
    case GameState::NeedsInstall: return "Queued";
    case GameState::Installing: return "Installing";
    case GameState::NeedsDecrypt: return "Encrypted";
    case GameState::Broken: return "Problem";
    }
    return "";
}

void init() {
    g_state.boot_start = ui::now();
    g_state.booting = settings().get_bool("ui.boot_splash", true);
    int start = settings().get_int("ui.start_page", 0);
    g_state.page = (Page)std::clamp(start, 0, (int)Page::Count - 1);
    g_state.page_anim = (float)g_state.page;
    reload_themes();
    library().start_scan();
    emu::start_core();
    audio::play_sfx(Sfx::Boot);
}

// Background jobs that need the core: firmware drops and encrypted dumps
static void core_jobs(float dt) {
    static float timer = 0.f;
    static std::set<std::string> tried;
    timer += dt;
    if (timer < 2.f || !emu::core_ready())
        return;
    timer = 0.f;
    static bool hinted = false;
    if (!hinted) {
        hinted = true;
        if (!emu::firmware_installed() && emu::pending_firmware_files().empty())
            toast("Add your PS Vita firmware in Settings > Firmware for the real Vita music and LiveAreas", 6.0);
    }
    if (emu::firmware_progress() < 0 && !emu::pending_firmware_files().empty()) {
        if (emu::install_pending_firmware([](const std::string &v) {
                post_ui([v] {
                    toast(v.empty() ? "Firmware install didn't finish. Check the files in the firmware folder." : "Firmware " + v + " installed", 5.0);
                    for (auto &g : library().games())
                        g->live = {};
                    reload_themes();
                    audio::rescan_music();
                });
            }))
            toast("Installing firmware...");
    }
    for (auto &g : library().games()) {
        if (g->state != GameState::NeedsDecrypt || tried.count(g->title_id))
            continue;
        tried.insert(g->title_id);
        g->state = GameState::Installing;
        g->status_text = "Decrypting";
        std::string title = g->title;
        emu::install_game(g, [title](bool ok, const std::string &) {
            post_ui([ok, title] {
                toast(ok ? title + " is ready" : "Couldn't decrypt " + title + " (missing license?)");
                library().start_scan();
            });
        });
        break; // one at a time
    }
}

// ---------------------------------------------------------------------------
// Shared pieces
// ---------------------------------------------------------------------------
void draw_hints(ImDrawList *dl, std::initializer_list<std::pair<const char *, std::string>> hints) {
    ImVec2 sz = ui::screen();
    float h = ui::S(kHintBar);
    dl->AddRectFilledMultiColor(ImVec2(0, sz.y - h * 1.6f), sz, IM_COL32(5, 7, 16, 0), IM_COL32(5, 7, 16, 0), IM_COL32(5, 7, 16, 220), IM_COL32(5, 7, 16, 220));
    // Measure to center
    float total = 0;
    for (auto &[b, l] : hints) {
        bool wide = strlen(b) > 1;
        total += (wide ? ui::text_size(20, b).x + ui::S(20) : ui::S(36)) + ui::S(10) + ui::text_size(22, l).x + ui::S(36);
    }
    ImVec2 pos((sz.x - total + ui::S(36)) / 2, sz.y - h + ui::S(16));
    for (auto &[b, l] : hints) {
        ImU32 c = ui::kText;
        if (!strcmp(b, "A"))
            c = ui::kMint;
        else if (!strcmp(b, "B"))
            c = ui::kPink;
        else if (!strcmp(b, "X"))
            c = ui::kCyan;
        else if (!strcmp(b, "Y"))
            c = ui::kAmber;
        ui::button_hint(dl, pos, b, c, l);
    }
}

void draw_menu_list(ImDrawList *dl, ImVec2 pos, float width, std::vector<MenuItem> &items, int &sel, bool focused, float item_h) {
    if (items.empty())
        return;
    sel = std::clamp(sel, 0, (int)items.size() - 1);
    if (focused) {
        int prev = sel;
        if (pressed(Down))
            sel = std::min(sel + 1, (int)items.size() - 1);
        if (pressed(Up))
            sel = std::max(sel - 1, 0);
        if (sel != prev)
            audio::play_sfx(Sfx::Move);
        auto &it = items[sel];
        if (it.enabled && it.on_lr) {
            if (pressed(Left)) {
                it.on_lr(-1);
                audio::play_sfx(Sfx::Move);
            }
            if (pressed(Right)) {
                it.on_lr(1);
                audio::play_sfx(Sfx::Move);
            }
        }
        if (it.enabled && pressed(A)) {
            if (it.on_a) {
                audio::play_sfx(Sfx::Select);
                it.on_a();
            } else if (it.on_lr) {
                it.on_lr(1);
                audio::play_sfx(Sfx::Move);
            }
        }
    }
    const auto &ptr = pointer();
    for (int i = 0; i < (int)items.size(); ++i) {
        ImVec2 a(pos.x, pos.y + i * ui::S(item_h + 8));
        ImVec2 b(a.x + width, a.y + ui::S(item_h));
        bool hot = ptr.active && ptr.x >= a.x && ptr.x <= b.x && ptr.y >= a.y && ptr.y <= b.y;
        if (hot && ptr.moved && sel != i) {
            sel = i;
        }
        if (hot && ptr.clicked && items[i].enabled) {
            sel = i;
            if (items[i].on_a)
                items[i].on_a();
            else if (items[i].on_lr)
                items[i].on_lr(1);
            audio::play_sfx(Sfx::Select);
        }
        float &f = ui::anim("ml" + std::to_string((uintptr_t)&items) + "_" + std::to_string(i));
        f = ui::approach(f, (i == sel && focused) ? 1.f : 0.f, 18.f, ImGui::GetIO().DeltaTime);
        dl->AddRectFilled(a, b, IM_COL32(18, 24, 50, 200), ui::S(14));
        if (f > 0.01f) {
            dl->AddRectFilled(a, b, ui::alpha(IM_COL32(30, 48, 96, 255), f), ui::S(14));
            ui::focus_ring(dl, a, b, ui::S(14), f);
        }
        ImU32 tc = items[i].enabled ? ui::kText : ui::kMuted;
        ImVec2 ls = ui::text_size(26, items[i].label);
        ui::text(dl, 26, ImVec2(a.x + ui::S(24), (a.y + b.y - ls.y) / 2), tc, items[i].label);
        if (!items[i].value.empty()) {
            std::string v = items[i].value;
            if (items[i].on_lr)
                v = "<  " + v + "  >";
            v = ui::ellipsize(24, v, width * 0.55f);
            ImVec2 vs = ui::text_size(24, v);
            ui::text(dl, 24, ImVec2(b.x - vs.x - ui::S(24), (a.y + b.y - vs.y) / 2), ui::kCyan, v);
        }
    }
}

// ---------------------------------------------------------------------------
// Top bar
// ---------------------------------------------------------------------------
static void icon(ImDrawList *dl, int kind, ImVec2 c, float s, ImU32 col) {
    float t = ui::S(2.6f);
    switch (kind) {
    case 0: { // home
        dl->PathLineTo(ImVec2(c.x - s, c.y - s * 0.05f));
        dl->PathLineTo(ImVec2(c.x, c.y - s * 0.9f));
        dl->PathLineTo(ImVec2(c.x + s, c.y - s * 0.05f));
        dl->PathStroke(col, t);
        dl->AddRect(ImVec2(c.x - s * 0.7f, c.y - s * 0.25f), ImVec2(c.x + s * 0.7f, c.y + s * 0.8f), col, 0, t);
        break;
    }
    case 1: { // library grid
        float g = s * 0.15f;
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 2; ++x) {
                ImVec2 a(c.x - s * 0.8f + x * (s * 0.8f + g), c.y - s * 0.8f + y * (s * 0.8f + g));
                dl->AddRect(a, ImVec2(a.x + s * 0.72f, a.y + s * 0.72f), col, ui::S(3), t);
            }
        break;
    }
    case 2: { // themes palette
        dl->AddCircle(c, s * 0.85f, col, 32, t);
        dl->AddCircleFilled(ImVec2(c.x - s * 0.35f, c.y - s * 0.2f), s * 0.14f, col);
        dl->AddCircleFilled(ImVec2(c.x + s * 0.1f, c.y - s * 0.45f), s * 0.14f, col);
        dl->AddCircleFilled(ImVec2(c.x + s * 0.4f, c.y - s * 0.05f), s * 0.14f, col);
        break;
    }
    case 3: { // settings gear
        dl->AddCircle(c, s * 0.38f, col, 24, t);
        for (int i = 0; i < 8; ++i) {
            float a = i * 3.14159f / 4.f;
            dl->AddLine(ImVec2(c.x + std::cos(a) * s * 0.55f, c.y + std::sin(a) * s * 0.55f), ImVec2(c.x + std::cos(a) * s * 0.85f, c.y + std::sin(a) * s * 0.85f), col, t * 1.4f);
        }
        break;
    }
    case 4: { // music note
        dl->AddLine(ImVec2(c.x + s * 0.3f, c.y - s * 0.8f), ImVec2(c.x + s * 0.3f, c.y + s * 0.45f), col, t);
        dl->AddLine(ImVec2(c.x + s * 0.3f, c.y - s * 0.8f), ImVec2(c.x + s * 0.8f, c.y - s * 0.55f), col, t);
        dl->AddCircleFilled(ImVec2(c.x + s * 0.05f, c.y + s * 0.5f), s * 0.3f, col);
        break;
    }
    }
}

void draw_top_bar(ImDrawList *dl, float dt) {
    auto &st = g_state;
    ImVec2 sz = ui::screen();
    float h = ui::S(kTopBar);
    const VitaTheme *theme = active_theme();
    ImU32 bar = IM_COL32(5, 7, 16, 190);
    if (theme && theme->bar_color)
        bar = ui::alpha((ImU32)theme->bar_color, 0.85f);
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(sz.x, h), bar);

    // Page icons
    const char *names[] = {"Home", "Library", "Themes", "Settings"};
    float x = ui::S(48);
    for (int i = 0; i < (int)Page::Count; ++i) {
        bool on = (int)st.page == i && st.view == 0;
        ImVec2 c(x + ui::S(30), h / 2);
        float &f = ui::anim("tb" + std::to_string(i));
        f = ui::approach(f, on ? 1.f : 0.f, 14.f, dt);
        dl->AddCircleFilled(c, ui::S(30), ui::alpha(ui::kCyan, 0.15f + 0.85f * f));
        if (f < 1.f)
            dl->AddCircleFilled(c, ui::S(30), ui::alpha(IM_COL32(28, 35, 64, 255), 1.f - f));
        icon(dl, i, c, ui::S(15), on ? ui::kDark : ui::kText);
        // Mouse click
        const auto &p = pointer();
        if (p.clicked && std::hypot(p.x - c.x, p.y - c.y) < ui::S(30)) {
            st.page = (Page)i;
            st.view = 0;
            audio::play_sfx(Sfx::Page);
        }
        x += ui::S(76);
        if (on) {
            ui::text(dl, 24, ImVec2(x, h / 2 - ui::text_size(24, names[i]).y / 2), ui::kText, names[i]);
            x += ui::text_size(24, names[i]).x + ui::S(24);
        }
    }

    // Open LiveAreas (mini bubbles), like the Vita's open apps
    x += ui::S(16);
    for (int i = 0; i < (int)st.open_live.size(); ++i) {
        auto &g = st.open_live[i];
        ImVec2 c(x + ui::S(24), h / 2);
        bool on = st.view == i + 1;
        auto tex = ui::image(g->icon(), 128);
        if (tex)
            ui::circle_image(dl, tex, c, ui::S(24));
        else
            dl->AddCircleFilled(c, ui::S(24), ui::kPanel2);
        if (on)
            dl->AddCircle(c, ui::S(27), ui::kCyan, 40, ui::S(3));
        const auto &p = pointer();
        if (p.clicked && std::hypot(p.x - c.x, p.y - c.y) < ui::S(24)) {
            st.view = i + 1;
            audio::play_sfx(Sfx::Page);
        }
        x += ui::S(58);
    }

    // Right side: now playing, controllers, clock
    SYSTEMTIME t;
    GetLocalTime(&t);
    char clock[32];
    bool h24 = settings().get_bool("ui.clock24", false);
    if (h24)
        snprintf(clock, sizeof(clock), "%02d:%02d", t.wHour, t.wMinute);
    else
        snprintf(clock, sizeof(clock), "%d:%02d %s", (t.wHour % 12) ? t.wHour % 12 : 12, t.wMinute, t.wHour < 12 ? "AM" : "PM");
    ImVec2 cs = ui::text_size(38, clock);
    float rx = sz.x - ui::S(48) - cs.x;
    ui::text(dl, 38, ImVec2(rx, h / 2 - cs.y / 2), ui::kText, clock);

    if (int fp = emu::firmware_progress(); fp >= 0) {
        std::string t = "Installing firmware " + std::to_string(fp) + "%";
        ImVec2 ts = ui::text_size(20, t);
        rx -= ts.x + ui::S(60);
        ui::pill(dl, ImVec2(rx, h / 2 - ts.y / 2 - ui::S(4)), 20, t, ui::kAmber, ui::kDark);
    }
    std::string np = audio::now_playing();
    if (!np.empty() && settings().get_bool("music.enabled", true)) {
        np = ui::ellipsize(22, np, ui::S(460));
        ImVec2 ns = ui::text_size(22, np);
        float nx = rx - ui::S(48) - ns.x;
        ui::text(dl, 22, ImVec2(nx, h / 2 - ns.y / 2), IM_COL32(185, 194, 230, 255), np);
        icon(dl, 4, ImVec2(nx - ui::S(26), h / 2), ui::S(13), IM_COL32(185, 194, 230, 255));
    }
}

// ---------------------------------------------------------------------------
// Boot splash
// ---------------------------------------------------------------------------
void draw_boot(ImDrawList *dl, float) {
    auto &st = g_state;
    ImVec2 sz = ui::screen();
    float t = (float)(ui::now() - st.boot_start);
    dl->AddRectFilled(ImVec2(0, 0), sz, ui::kInk);
    // Rings
    for (int i = 0; i < 3; ++i) {
        float r = ui::S(180 + i * 140) * ui::ease_out(t / (1.2f + i * 0.3f));
        dl->AddCircle(ImVec2(sz.x / 2, sz.y * 0.44f), r, ui::alpha(i == 1 ? ui::kViolet : ui::kCyan, 0.12f), 96, ui::S(2));
    }
    // Logo: two blades sliding in, then the dot
    float a = ui::ease_out((t - 0.1f) / 0.7f);
    float k = ui::S(1.3f);
    ImVec2 o(sz.x / 2 - 84 * k, sz.y * 0.44f - 74 * k);
    float slide = (1.f - a) * ui::S(120);
    auto P = [&](float x, float y, float dx) { return ImVec2(o.x + x * k + dx, o.y + y * k); };
    ImVec2 left[4] = {P(0, 0, -slide), P(44, 0, -slide), P(84, 96, -slide), P(84, 148, -slide)};
    ImVec2 right[4] = {P(168, 0, slide), P(124, 0, slide), P(84, 96, slide), P(84, 148, slide)};
    dl->AddConvexPolyFilled(left, 4, ui::alpha(ui::kCyan, a));
    dl->AddConvexPolyFilled(right, 4, ui::alpha(ui::kViolet, a));
    float d = ui::ease_out((t - 0.7f) / 0.4f);
    if (d > 0)
        dl->AddCircleFilled(P(84, 34, 0), 14 * k * (0.5f + 0.5f * d), ui::alpha(ui::kText, d));
    // Wordmark
    float w = ui::ease_out((t - 0.9f) / 0.6f);
    if (w > 0) {
        std::string word = "V E X E L";
        ImVec2 ws = ui::text_size(76, word);
        ui::text(dl, 76, ImVec2(sz.x / 2 - ws.x / 2, sz.y * 0.44f + ui::S(150) + (1 - w) * ui::S(20)), ui::alpha(ui::kText, w), word);
        std::string tag = "PS VITA EMULATION, BUILT FOR XBOX";
        ImVec2 ts = ui::text_size(22, tag);
        ui::text(dl, 22, ImVec2(sz.x / 2 - ts.x / 2, sz.y * 0.44f + ui::S(256)), ui::alpha(ui::kMuted, w), tag);
    }
    // Progress bar follows the library scan
    float bar_w = ui::S(320);
    float prog = std::min(1.f, t / 2.4f);
    if (library().scanning())
        prog = std::min(prog, 0.85f);
    ImVec2 ba(sz.x / 2 - bar_w / 2, sz.y - ui::S(150));
    dl->AddRectFilled(ba, ImVec2(ba.x + bar_w, ba.y + ui::S(5)), IM_COL32(26, 31, 51, 255), ui::S(3));
    dl->AddRectFilled(ba, ImVec2(ba.x + bar_w * prog, ba.y + ui::S(5)), ui::kCyan, ui::S(3));
    std::string status = library().scanning() ? "Loading your library..." : "Ready";
    ImVec2 ss = ui::text_size(20, status);
    ui::text(dl, 20, ImVec2(sz.x / 2 - ss.x / 2, ba.y + ui::S(22)), ui::kMuted, status);

    bool done = t > 2.6f && !library().scanning();
    if (t > 8.f)
        done = true; // never block on a slow drive
    if (done || (t > 0.8f && (pressed(A) || pressed(B))))
        st.booting = false;
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------
// Text entry: keys are handled first each frame (so nothing behind the box reacts),
// the box itself is drawn last, on top of everything.
static void text_input_keys() {
    if (pressed(A) || pressed(Menu)) {
        text_input::finish(true);
        audio::play_sfx(Sfx::Select);
    } else if (pressed(B)) {
        text_input::finish(false);
        audio::play_sfx(Sfx::Back);
    } else if (pressed(X)) {
        text_input::backspace();
    }
    consume();
}

static void draw_text_input(ImDrawList *dl) {
    ImVec2 sz = ui::screen();
    dl->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(0, 0, 0, 170));
    ImVec2 a(sz.x / 2 - ui::S(560), sz.y * 0.3f), b(sz.x / 2 + ui::S(560), sz.y * 0.3f + ui::S(220));
    dl->AddRectFilled(a, b, ui::kPanel, ui::S(22));
    ui::text(dl, 28, ImVec2(a.x + ui::S(36), a.y + ui::S(28)), ui::kText, ui::ellipsize(28, text_input::title(), b.x - a.x - ui::S(72)));
    ImVec2 fa(a.x + ui::S(36), a.y + ui::S(86)), fb(b.x - ui::S(36), a.y + ui::S(150));
    dl->AddRectFilled(fa, fb, IM_COL32(8, 12, 28, 255), ui::S(12));
    dl->AddRect(fa, fb, ui::kCyan, ui::S(12), ui::S(2));
    std::string t = text_input::text();
    bool caret = std::fmod(ui::now(), 1.0) < 0.5;
    std::string shown = t.size() > 60 ? "..." + t.substr(t.size() - 60) : t;
    ui::text(dl, 26, ImVec2(fa.x + ui::S(16), fa.y + ui::S(16)), ui::kText, shown + (caret ? "|" : ""));
    ui::text(dl, 20, ImVec2(a.x + ui::S(36), b.y - ui::S(50)), ui::kMuted, "Type with the on-screen or a USB keyboard.  A / Enter: done   B / Esc: cancel   X: delete");
}

static void draw_toasts(ImDrawList *dl) {
    auto &st = g_state;
    double t = ui::now();
    st.toasts.erase(std::remove_if(st.toasts.begin(), st.toasts.end(), [&](const Toast &x) { return x.until < t; }), st.toasts.end());
    ImVec2 sz = ui::screen();
    float y = ui::S(kTopBar + 20);
    for (auto &x : st.toasts) {
        float life = (float)std::min(1.0, std::min((x.until - t) / 0.4, 1.0));
        ImVec2 ts = ui::text_size(24, x.text, ui::S(700));
        ImVec2 a(sz.x - ui::S(48) - ts.x - ui::S(48), y), b(sz.x - ui::S(48), y + ts.y + ui::S(36));
        dl->AddRectFilled(a, b, ui::alpha(IM_COL32(18, 24, 52, 240), life), ui::S(16));
        dl->AddRectFilled(a, ImVec2(a.x + ui::S(6), b.y), ui::alpha(ui::kCyan, life), ui::S(3));
        ui::text(dl, 24, ImVec2(a.x + ui::S(28), a.y + ui::S(18)), ui::alpha(ui::kText, life), x.text, ui::S(700));
        y = b.y + ui::S(12);
    }
}

void frame(float dt) {
    auto &st = g_state;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    {
        std::vector<std::function<void()>> run;
        {
            std::lock_guard<std::mutex> l(g_post_mutex);
            run.swap(g_posted);
        }
        for (auto &f : run)
            f();
    }

    core_jobs(dt);
    if (st.booting) {
        draw_boot(dl, dt);
        return;
    }

    // Keep the bubble list in sync with the library
    if (library().generation() != st.seen_generation) {
        st.seen_generation = library().generation();
        st.home_list = library().sorted((SortMode)settings().get_int("home.sort", 0), settings().get_bool("home.favorites_first", true), settings().get_bool("home.show_homebrew", true) ? 0 : 0);
        if (!settings().get_bool("home.show_homebrew", true))
            st.home_list.erase(std::remove_if(st.home_list.begin(), st.home_list.end(), [](const GamePtr &g) { return g->homebrew; }), st.home_list.end());
        // Close LiveAreas of games that disappeared
        auto all = library().games();
        st.open_live.erase(std::remove_if(st.open_live.begin(), st.open_live.end(), [&](const GamePtr &g) { return std::find(all.begin(), all.end(), g) == all.end(); }), st.open_live.end());
        st.view = std::min(st.view, (int)st.open_live.size());
    }

    background::draw(dl, dt);

    bool typing = text_input::active();
    if (typing)
        text_input_keys();
    bool overlay = st.overlay != Overlay::None;
    bool focused = !typing && !overlay;

    // Global navigation
    if (focused) {
        if (pressed(LB) || pressed(RB)) {
            int dir = pressed(RB) ? 1 : -1;
            st.view = 0;
            st.page = (Page)(((int)st.page + dir + (int)Page::Count) % (int)Page::Count);
            audio::play_sfx(Sfx::Page);
        }
        if ((st.page == Page::Home || st.view > 0) && (pressed(LT) || pressed(RT)) && !st.open_live.empty()) {
            int dir = pressed(RT) ? 1 : -1;
            st.view = std::clamp(st.view + dir, 0, (int)st.open_live.size());
            audio::play_sfx(Sfx::Page);
        }
        if (pressed(View)) {
            audio::next_track();
            toast("Next track");
        }
        if (pressed(Menu) && st.view == 0 && st.page != Page::Settings) {
            st.page = Page::Settings;
            audio::play_sfx(Sfx::Page);
        }
    }

    st.page_anim = ui::approach(st.page_anim, (float)st.page, 12.f, dt);
    st.view_anim = ui::approach(st.view_anim, (float)st.view, 12.f, dt);

    // Pages slide horizontally; LiveAreas slide in from the right of Home
    ImVec2 sz = ui::screen();
    for (int i = 0; i < (int)Page::Count; ++i) {
        float off = (float)i - st.page_anim;
        if (std::fabs(off) > 0.999f)
            continue;
        float a = 1.f - std::fabs(off);
        bool page_focus = focused && st.view == 0 && (int)st.page == i && std::fabs(off) < 0.3f;
        float shift = off * sz.x * 0.35f + st.view_anim * -sz.x * (i == 0 ? 1.f : 0.f);
        if (i != 0 && st.view_anim > 0.01f)
            a *= 1.f - std::min(1.f, st.view_anim);
        // Draw the page, then slide everything it drew by `shift`
        dl->AddDrawCmd();
        int c0 = dl->CmdBuffer.Size - 1;
        int v0 = dl->VtxBuffer.Size;
        switch ((Page)i) {
        case Page::Home: draw_home(dl, dt, page_focus, a); break;
        case Page::Library: draw_library(dl, dt, page_focus, a); break;
        case Page::Themes: draw_themes(dl, dt, page_focus, a); break;
        case Page::Settings: draw_settings(dl, dt, page_focus, a); break;
        default: break;
        }
        if (shift != 0.f) {
            for (int v = v0; v < dl->VtxBuffer.Size; ++v)
                dl->VtxBuffer[v].pos.x += shift;
            for (int c = c0; c < dl->CmdBuffer.Size; ++c) {
                dl->CmdBuffer[c].ClipRect.x = std::max(0.f, dl->CmdBuffer[c].ClipRect.x + shift);
                dl->CmdBuffer[c].ClipRect.z = std::min(sz.x, dl->CmdBuffer[c].ClipRect.z + shift);
            }
        }
        dl->AddDrawCmd();
    }

    // LiveAreas
    for (int i = 0; i < (int)st.open_live.size(); ++i) {
        float off = (float)(i + 1) - st.view_anim;
        if (std::fabs(off) > 0.999f)
            continue;
        bool lf = focused && st.view == i + 1 && std::fabs(off) < 0.3f;
        dl->AddDrawCmd();
        int c0 = dl->CmdBuffer.Size - 1;
        int v0 = dl->VtxBuffer.Size;
        draw_livearea(dl, dt, st.open_live[i], lf, 1.f - std::fabs(off));
        float shift = off * sz.x;
        for (int v = v0; v < dl->VtxBuffer.Size; ++v)
            dl->VtxBuffer[v].pos.x += shift;
        for (int c = c0; c < dl->CmdBuffer.Size; ++c) {
            dl->CmdBuffer[c].ClipRect.x = std::max(0.f, dl->CmdBuffer[c].ClipRect.x + shift);
            dl->CmdBuffer[c].ClipRect.z = std::min(sz.x, dl->CmdBuffer[c].ClipRect.z + shift);
        }
        dl->AddDrawCmd();
    }

    draw_top_bar(dl, dt);

    if (overlay)
        draw_overlay(dl, dt);
    if (typing)
        draw_text_input(dl);
    draw_toasts(dl);
}

} // namespace vexel::shell
