#include "audio.h"
#include "background.h"
#include "emu.h"
#include "fsutil.h"
#include "ftp.h"
#include "gpu.h"
#include "input.h"
#include "settings.h"
#include "shell.h"
#include "text_input.h"
#include "themes.h"

using namespace vexel::input;

namespace vexel::shell {

void pick_folder_and_add();
void pick_folder(std::function<void(const std::wstring &)> done);
void pick_file_into(const std::vector<std::wstring> &exts, const std::wstring &dest_dir, std::function<void(bool, const std::wstring &)> done);

// ---------------------------------------------------------------------------
// Setting item builders (shared with per-game settings)
// ---------------------------------------------------------------------------
static MenuItem toggle(Settings &s, const std::string &label, const std::string &key, bool def, std::function<void()> changed = nullptr) {
    MenuItem m;
    m.label = label;
    bool v = s.get_bool(key, def);
    m.value = v ? "On" : "Off";
    m.on_lr = [&s, key, def, changed](int) {
        s.set_bool(key, !s.get_bool(key, def));
        s.save();
        if (changed)
            changed();
    };
    return m;
}

static MenuItem choice(Settings &s, const std::string &label, const std::string &key, std::vector<std::string> opts, int def, std::function<void()> changed = nullptr) {
    MenuItem m;
    m.label = label;
    int v = std::clamp(s.get_int(key, def), 0, (int)opts.size() - 1);
    m.value = opts[v];
    int n = (int)opts.size();
    m.on_lr = [&s, key, def, n, changed](int dir) {
        int cur = std::clamp(s.get_int(key, def), 0, n - 1);
        s.set_int(key, (cur + dir + n) % n);
        s.save();
        if (changed)
            changed();
    };
    return m;
}

static MenuItem slider(Settings &s, const std::string &label, const std::string &key, float lo, float hi, float step, float def, bool percent, std::function<void()> changed = nullptr) {
    MenuItem m;
    m.label = label;
    float v = s.get_float(key, def);
    char buf[32];
    if (percent)
        snprintf(buf, sizeof(buf), "%d%%", (int)std::lround(v * 100));
    else
        snprintf(buf, sizeof(buf), "%.1f", v);
    m.value = buf;
    m.on_lr = [&s, key, lo, hi, step, def, changed](int dir) {
        float v = std::clamp(s.get_float(key, def) + step * dir, lo, hi);
        s.set_float(key, v);
        s.save();
        if (changed)
            changed();
    };
    return m;
}

static MenuItem action(const std::string &label, const std::string &value, std::function<void()> fn) {
    MenuItem m;
    m.label = label;
    m.value = value;
    m.on_a = std::move(fn);
    return m;
}

static MenuItem text_item(const std::string &label, const std::string &key, bool secret, std::function<void()> changed = nullptr) {
    MenuItem m;
    m.label = label;
    std::string v = settings().get(key);
    m.value = v.empty() ? "Not set" : (secret ? std::string(std::min<size_t>(v.size(), 6), '*') + v.substr(v.size() > 4 ? v.size() - 4 : 0) : v);
    m.on_a = [label, key, changed] {
        text_input::begin(label, settings().get(key), [key, changed](bool ok, const std::string &t) {
            if (!ok)
                return;
            std::string v = t;
            while (!v.empty() && (v.back() == ' ' || v.back() == '\n'))
                v.pop_back();
            settings().set(key, v);
            settings().save();
            if (changed)
                changed();
            toast("Saved");
        });
    };
    return m;
}

// Emulation settings (global or per game). `s` is the store, prefix chooses scope.
void build_emu_items(std::vector<MenuItem> &items, Settings &s, const std::string &prefix, int group) {
    auto K = [&](const char *k) { return prefix + k; };
    if (group == 0) { // graphics
        items.push_back(choice(s, "Internal resolution", K("resolution"), {"1x (960x544)", "2x (1920x1088)", "3x (2880x1632)", "4x (3840x2176)"}, 0));
        items.push_back(choice(s, "Upscaler", K("upscaler"), {"Bilinear", "Nearest", "FSR 1", "FSR 1 (sharp)"}, 2));
        items.push_back(slider(s, "FSR sharpness", K("fsr_sharpness"), 0.f, 1.f, 0.1f, 0.5f, true));
        items.push_back(choice(s, "Texture filtering", K("aniso"), {"Off", "2x", "4x", "8x", "16x"}, 2));
        items.push_back(choice(s, "Aspect ratio", K("aspect"), {"Original (Vita)", "Stretch to 16:9", "Integer scale"}, 0));
        items.push_back(toggle(s, "V-Sync", K("vsync"), true));
        items.push_back(toggle(s, "Frame generation (30 fps games shown at 60)", K("framegen"), true));
        items.push_back(toggle(s, "Frame pacing (smooths hitches)", K("frame_pacing"), true));
        items.push_back(choice(s, "Frame rate", K("fps_cap"), {"Game default", "30 FPS", "60 FPS", "Unlocked"}, 0));
        items.push_back(toggle(s, "Surface sync (fixes some effects)", K("surface_sync"), false));
    } else if (group == 1) { // performance
        items.push_back(toggle(s, "Shader cache", K("shader_cache"), true));
        items.push_back(toggle(s, "Background shader compiling", K("async_shaders"), true));
        items.push_back(toggle(s, "Texture cache", K("texture_cache"), true));
        items.push_back(toggle(s, "CPU optimizations", K("cpu_opt"), true));
        items.push_back(toggle(s, "High accuracy (slower)", K("high_accuracy"), false));
        items.push_back(choice(s, "Performance overlay", K("overlay"), {"Off", "FPS", "FPS + frame time + RAM"}, 0));
        items.push_back(toggle(s, "PS TV mode", K("pstv"), false));
    } else if (group == 2) { // controls
        items.push_back(choice(s, "Confirm button", K("confirm"), {"Cross (A)", "Circle (B)"}, 0));
        items.push_back(choice(s, "Right stick click", K("rs_click"), {"Front touch tap", "Rear touch tap", "Nothing"}, 0));
        items.push_back(choice(s, "Touch screen", K("touch_mode"), {"Right stick cursor", "Off"}, 0));
        items.push_back(toggle(s, "Rumble", K("rumble"), true));
    }
}

// ---------------------------------------------------------------------------
// Themes page
// ---------------------------------------------------------------------------
void draw_themes(ImDrawList *dl, float dt, bool focused, float alpha_) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    float left = ui::S(64), top = ui::S(kTopBar + 28);
    ui::text(dl, 44, ImVec2(left, top), ui::alpha(ui::kText, alpha_), "Themes");
    std::string sub = "Vexel backgrounds, plus any PS Vita themes in " + narrow(paths().themes_drop);
    ui::text(dl, 22, ImVec2(left + ui::text_size(44, "Themes").x + ui::S(20), top + ui::S(18)), ui::alpha(ui::kMuted, alpha_), ui::ellipsize(22, sub, sz.x - ui::S(500)));

    const auto &pals = background::palettes();
    const auto &vt = themes();
    int count = (int)pals.size() + (int)vt.size();
    const int cols = 4;
    float gap = ui::S(32);
    float cw = (sz.x - left * 2 - gap * (cols - 1)) / cols, ch = cw * 0.62f;
    st.theme_sel = std::clamp(st.theme_sel, 0, count - 1);

    auto apply = [&](int i) {
        if (i < (int)pals.size()) {
            settings().set_int("ui.background", i);
            settings().set("theme.active", "");
        } else {
            settings().set("theme.active", vt[i - pals.size()].id);
        }
        settings().save();
        audio::rescan_music();
        audio::play_sfx(Sfx::Select);
    };

    if (focused) {
        int prev = st.theme_sel;
        if (pressed(Right) && st.theme_sel + 1 < count)
            st.theme_sel++;
        if (pressed(Left) && st.theme_sel > 0)
            st.theme_sel--;
        if (pressed(Down) && st.theme_sel + cols < count)
            st.theme_sel += cols;
        if (pressed(Up) && st.theme_sel - cols >= 0)
            st.theme_sel -= cols;
        if (prev != st.theme_sel)
            audio::play_sfx(Sfx::Move);
        if (pressed(A))
            apply(st.theme_sel);
        if (pressed(X)) {
            reload_themes();
            audio::rescan_music();
            toast("Themes reloaded");
        }
    }
    std::string active = settings().get("theme.active");
    int active_pal = settings().get_int("ui.background", 0);
    float y0 = top + ui::S(90);
    int row = st.theme_sel / cols;
    float scroll = ui::anim("theme_scroll");
    scroll = ui::approach(scroll, std::max(0.f, row * (ch + gap + ui::S(40)) - ui::S(200)), 10.f, dt);
    ui::anim("theme_scroll") = scroll;
    dl->PushClipRect(ImVec2(0, y0 - ui::S(20)), ImVec2(sz.x, sz.y - ui::S(kHintBar)), true);
    for (int i = 0; i < count; ++i) {
        int r = i / cols, c = i % cols;
        ImVec2 a(left + c * (cw + gap), y0 + r * (ch + gap + ui::S(40)) - scroll), b(a.x + cw, a.y + ch);
        bool sel = focused && i == st.theme_sel;
        bool is_active;
        std::string name, tag;
        if (i < (int)pals.size()) {
            const auto &p = pals[i];
            dl->AddRectFilledMultiColor(a, b, p.top, p.top, p.bottom, p.bottom);
            for (int w = 0; w < 3; ++w)
                dl->AddRectFilled(ImVec2(a.x, a.y + ch * (0.55f + w * 0.12f)), ImVec2(b.x, b.y), p.wave[w]);
            name = p.name;
            tag = "Vexel";
            is_active = active.empty() && active_pal == i;
        } else {
            const auto &t = vt[i - pals.size()];
            std::wstring img = !t.preview.empty() ? t.preview : (!t.backgrounds.empty() ? t.backgrounds[0] : L"");
            auto tex = img.empty() ? nullptr : ui::image(img, 640);
            if (tex)
                ui::cover_image(dl, tex, a, b, ui::S(18), ui::alpha(IM_COL32_WHITE, alpha_));
            else
                dl->AddRectFilled(a, b, ui::kPanel2, ui::S(18));
            name = t.title;
            tag = t.bgm.empty() ? "Vita theme" : "Vita theme  +  music";
            is_active = active == t.id;
        }
        dl->AddRect(a, b, ui::alpha(IM_COL32(255, 255, 255, 40), alpha_), ui::S(18), ui::S(2));
        if (sel)
            ui::focus_ring(dl, a, b, ui::S(18), 1.f);
        ui::text(dl, 24, ImVec2(a.x + ui::S(4), b.y + ui::S(10)), ui::alpha(ui::kText, alpha_), ui::ellipsize(24, name, cw - ui::S(160)));
        ui::text(dl, 18, ImVec2(a.x + ui::S(4), b.y + ui::S(40)), ui::alpha(ui::kMuted, alpha_), tag);
        if (is_active)
            ui::pill(dl, ImVec2(b.x - ui::S(110), b.y + ui::S(12)), 18, "In use", ui::alpha(ui::kMint, alpha_), ui::kDark);
        const auto &ptr = pointer();
        if (focused && ptr.clicked && ptr.x > a.x && ptr.x < b.x && ptr.y > a.y && ptr.y < b.y) {
            st.theme_sel = i;
            apply(i);
        }
    }
    dl->PopClipRect();
    if (focused)
        draw_hints(dl, {{"A", "Use"}, {"X", "Reload themes"}, {"LB/RB", "Pages"}});
}

// ---------------------------------------------------------------------------
// Settings page
// ---------------------------------------------------------------------------
static const char *kCats[] = {"General", "Library", "Art & info", "Audio", "Appearance", "Graphics", "Performance", "Controls", "Firmware", "System"};
constexpr int kCatCount = 10;

static void build(int cat, std::vector<MenuItem> &items) {
    Settings &s = settings();
    switch (cat) {
    case 0:
        items.push_back(toggle(s, "24-hour clock", "ui.clock24", false));
        items.push_back(choice(s, "Start on", "ui.start_page", {"Home", "Library"}, 0));
        items.push_back(toggle(s, "Boot animation", "ui.boot_splash", true));
        items.push_back(choice(s, "LiveArea language", "ui.lang", {"English", "Japanese", "French", "Spanish", "German", "Italian"}, 0, [] {
            for (auto &g : library().games())
                g->live = {};
        }));
        items.push_back(toggle(s, "Show homebrew on Home", "home.show_homebrew", true, [] { library().start_scan(); }));
        items.push_back(toggle(s, "Favorites first on Home", "home.favorites_first", true, [] { library().start_scan(); }));
        items.push_back(choice(s, "Home order", "home.sort", {"A-Z", "Last played", "Most played", "Title ID"}, 0, [] { library().start_scan(); }));
        break;
    case 1: {
        auto folders = library().folders();
        items.push_back(action("Game folders", std::to_string(folders.size()) + " added", [] { open_overlay(Overlay::Folders); }));
        items.push_back(action("Add a folder", "", [] { pick_folder_and_add(); }));
        items.push_back(action("Rescan library", library().scanning() ? "Scanning..." : "", [] {
            library().start_scan();
            toast("Rescanning your games");
        }));
        items.push_back(toggle(s, "Favorites first in Library", "library.favorites_first", false));
        items.push_back(action("Installed games live in", narrow(fsx::join(paths().vita, L"ux0\\app")), nullptr));
        break;
    }
    case 2:
        items.push_back(text_item("SteamGridDB API key", "art.steamgriddb_key", true, [] { art::retry_all(); }));
        items.push_back(toggle(s, "libretro covers when there's no key", "art.libretro", true, [] { art::retry_all(); }));
        items.push_back(text_item("IGDB client ID (Twitch)", "meta.igdb_client_id", false, [] { art::retry_all(); }));
        items.push_back(text_item("IGDB client secret", "meta.igdb_client_secret", true, [] { art::retry_all(); }));
        items.push_back(action("Refresh all art and info", "", [] {
            for (auto &g : library().games())
                art::refresh(g);
            toast("Fetching art again");
        }));
        break;
    case 3:
        items.push_back(slider(s, "Master volume", "audio.master", 0.f, 1.f, 0.05f, 1.f, true, audio::apply_settings));
        items.push_back(toggle(s, "Menu music", "music.enabled", true, audio::apply_settings));
        items.push_back(slider(s, "Music volume", "music.volume", 0.f, 1.f, 0.05f, 0.55f, true, audio::apply_settings));
        items.push_back(choice(s, "Music", "music.mode", {"Mix: Vita + Vexel + yours", "PS Vita music only", "Vexel music only", "My music only"}, 0, audio::next_track));
        items.push_back(action("Skip song", audio::now_playing(), [] { audio::next_track(); }));
        items.push_back(action("Rescan music", "", [] {
            reload_themes();
            audio::rescan_music();
            toast("Music list updated");
        }));
        items.push_back(action("Your music folder", narrow(paths().music), nullptr));
        items.push_back(toggle(s, "Sound effects", "sfx.enabled", true, audio::apply_settings));
        items.push_back(slider(s, "Sound effect volume", "sfx.volume", 0.f, 1.f, 0.05f, 0.7f, true, audio::apply_settings));
        break;
    case 4: {
        std::vector<std::string> names;
        for (auto &p : background::palettes())
            names.push_back(p.name);
        items.push_back(choice(s, "Background", "ui.background", names, 0, [] { settings().set("theme.active", ""); }));
        items.push_back(toggle(s, "Background motion", "ui.motion", true));
        items.push_back(action("Vita themes", std::to_string(themes().size()) + " found", [] { state().page = Page::Themes; }));
        break;
    }
    case 5:
        build_emu_items(items, s, "emu.", 0);
        break;
    case 6:
        build_emu_items(items, s, "emu.", 1);
        break;
    case 7:
        build_emu_items(items, s, "emu.", 2);
        break;
    case 8: {
        items.push_back(action("Firmware", emu::firmware_installed() ? emu::firmware_version() : "Not installed", nullptr));
        auto pend = emu::pending_firmware_files();
        items.push_back(action("Firmware files found", pend.empty() ? "None" : std::to_string(pend.size()), nullptr));
        items.push_back(action("Choose a firmware file (.PUP)", "", [] {
            pick_file_into({L".pup"}, paths().firmware_drop, [](bool ok, const std::wstring &name) {
                toast(ok ? narrow(name) + " added. Vexel installs it right away." : "Couldn't copy " + narrow(name));
            });
        }));
        items.push_back(action("Or put PUP files in", narrow(paths().firmware_drop), nullptr));
        items.push_back(action("Check now", "", [] {
            auto p = emu::pending_firmware_files();
            if (p.empty())
                message("No firmware files yet", "Copy PSVUPDAT.PUP (and the font package PSP2UPDAT.PUP) into:\n" + narrow(paths().firmware_drop) + "\n\nVexel installs them as soon as it sees them.");
            else
                message("Firmware found", "Found " + std::to_string(p.size()) + " file(s). " + emu::core_status());
        }));
        break;
    }
    case 9: {
        {
            // Cycle through drives with left/right, A moves Vexel's data there
            static int pick = -1;
            std::vector<std::wstring> roots;
            for (auto &r : fsx::removable_roots())
                roots.push_back(fsx::join(r, L"Vexel"));
            roots.push_back(fsx::join(fsx::local_dir(), L"Vexel"));
            if (pick < 0 || pick >= (int)roots.size()) {
                pick = 0;
                for (int i = 0; i < (int)roots.size(); ++i)
                    if (fsx::lower(roots[i]) == fsx::lower(paths().data))
                        pick = i;
            }
            MenuItem m;
            m.label = "Data location";
            bool same = fsx::lower(roots[pick]) == fsx::lower(paths().data);
            m.value = narrow(roots[pick]) + (same ? "  (in use)" : "  (press A to move)");
            int n = (int)roots.size();
            m.on_lr = [n](int dir) { pick = (pick + dir + n) % n; };
            std::wstring target = roots[pick];
            m.on_a = [target] {
                if (fsx::lower(target) == fsx::lower(paths().data))
                    return;
                if (move_data_root(target)) {
                    library().start_scan();
                    reload_themes();
                    audio::rescan_music();
                    toast("Vexel now keeps its data in " + narrow(target));
                } else {
                    toast("Can't write to " + narrow(target));
                }
            };
            items.push_back(m);
        }
        items.push_back(action("Choose a folder for Vexel's data", "", [] {
            pick_folder([](const std::wstring &folder) {
                std::wstring target = fsx::join(folder, L"Vexel");
                if (move_data_root(target)) {
                    library().start_scan();
                    reload_themes();
                    audio::rescan_music();
                    toast("Vexel now keeps its data in " + narrow(target));
                } else {
                    toast("Can't write to " + narrow(folder));
                }
            });
        }));
        items.push_back(action("Graphics", gpu().adapter_name() + "  (Direct3D 12)", nullptr));
        items.push_back(action("Version", "Vexel " VEXEL_VERSION, nullptr));
        items.push_back(action("Emulation core", emu::core_available() ? "Ready" : "Not in this build", [] { message("Emulation core", emu::core_status()); }));
        items.push_back(action("Preview the in-game menu", "", [] { open_overlay(Overlay::QuickMenu); }));
        items.push_back(action("Clear art cache", "", [] {
            for (auto &e : fsx::list_dir(paths().art_cache))
                fsx::remove_file(fsx::join(paths().art_cache, e.name));
            for (auto &g : library().games())
                art::refresh(g);
            toast("Art cache cleared");
        }));
        items.push_back(action("Log file", narrow(fsx::join(fsx::local_dir(), L"vexel.log")), nullptr));
#ifdef VEXEL_DEV_BUILD
        {
            MenuItem m = toggle(s, "FTP server (dev build)", "dev.ftp", true, [] {
                if (settings().get_bool("dev.ftp", true))
                    ftp::start(2121);
                else
                    ftp::stop();
            });
            if (ftp::running())
                m.value = ftp::address();
            items.push_back(m);
        }
#endif
        break;
    }
    }
}

void draw_settings(ImDrawList *dl, float dt, bool focused, float alpha_) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    float left = ui::S(64), top = ui::S(kTopBar + 28);
    ui::text(dl, 44, ImVec2(left, top), ui::alpha(ui::kText, alpha_), "Settings");

    static bool on_cats = true;
    if (focused) {
        if (pressed(LT) && st.set_cat > 0) {
            st.set_cat--;
            st.set_item = 0;
            audio::play_sfx(Sfx::Page);
        }
        if (pressed(RT) && st.set_cat < kCatCount - 1) {
            st.set_cat++;
            st.set_item = 0;
            audio::play_sfx(Sfx::Page);
        }
    }

    // Categories
    float cy = top + ui::S(90);
    float cat_w = ui::S(360);
    for (int i = 0; i < kCatCount; ++i) {
        ImVec2 a(left, cy + i * ui::S(70)), b(left + cat_w, cy + i * ui::S(70) + ui::S(58));
        bool sel = i == st.set_cat;
        float &f = ui::anim("sc" + std::to_string(i));
        f = ui::approach(f, sel ? 1.f : 0.f, 16.f, dt);
        if (f > 0.01f)
            dl->AddRectFilled(a, b, ui::alpha(ui::kCyan, f * alpha_), ui::S(16));
        ui::text(dl, 26, ImVec2(a.x + ui::S(22), a.y + ui::S(14)), ui::alpha(sel ? ui::kDark : ui::kText, alpha_), kCats[i]);
        if (focused && on_cats && sel)
            ui::focus_ring(dl, a, b, ui::S(16), 1.f);
        const auto &p = pointer();
        if (focused && p.clicked && p.x > a.x && p.x < b.x && p.y > a.y && p.y < b.y) {
            st.set_cat = i;
            st.set_item = 0;
            on_cats = false;
            audio::play_sfx(Sfx::Page);
        }
    }

    // Items
    std::vector<MenuItem> items;
    build(st.set_cat, items);
    float ix = left + cat_w + ui::S(48);
    float iw = sz.x - ix - ui::S(64);
    if (focused && on_cats) {
        int prev = st.set_cat;
        if (pressed(Down) && st.set_cat < kCatCount - 1)
            st.set_cat++;
        if (pressed(Up) && st.set_cat > 0)
            st.set_cat--;
        if (prev != st.set_cat) {
            st.set_item = 0;
            audio::play_sfx(Sfx::Move);
        }
        if (pressed(A) || pressed(Right)) {
            on_cats = false;
            audio::play_sfx(Sfx::Select);
            consume();
        }
    } else if (focused) {
        if (pressed(B) || (pressed(Left) && !(st.set_item < (int)items.size() && items[st.set_item].on_lr))) {
            on_cats = true;
            audio::play_sfx(Sfx::Back);
            consume();
        }
    }
    // Scroll
    float item_h = 64.f;
    float list_top = cy;
    float view_h = sz.y - ui::S(kHintBar) - list_top - ui::S(20);
    float sel_y = st.set_item * ui::S(item_h + 8);
    float target = std::max(0.f, sel_y - view_h * 0.5f);
    st.set_scroll = ui::approach(st.set_scroll, target, 12.f, dt);
    dl->PushClipRect(ImVec2(ix - ui::S(20), list_top - ui::S(14)), ImVec2(sz.x, sz.y - ui::S(kHintBar)), true);
    draw_menu_list(dl, ImVec2(ix, list_top - st.set_scroll), iw, items, st.set_item, focused && !on_cats, item_h);
    dl->PopClipRect();

    if (st.set_cat >= 5 && st.set_cat <= 7)
        ui::text(dl, 20, ImVec2(ix, sz.y - ui::S(kHintBar + 40)), ui::alpha(ui::kMuted, alpha_), "These apply to every game. Change them for one game from its LiveArea (X).");

    if (focused) {
        if (on_cats)
            draw_hints(dl, {{"A", "Open"}, {"LT/RT", "Categories"}, {"LB/RB", "Pages"}});
        else
            draw_hints(dl, {{"A", "Change"}, {"B", "Back"}, {"LT/RT", "Categories"}, {"LB/RB", "Pages"}});
    }
}

} // namespace vexel::shell
