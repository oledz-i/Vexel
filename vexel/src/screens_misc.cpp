#include "audio.h"
#include "emu.h"
#include "fsutil.h"
#include "input.h"
#include "settings.h"
#include "shell.h"
#include "text_input.h"

using namespace vexel::input;

namespace vexel::shell {

void build_emu_items(std::vector<MenuItem> &items, Settings &s, const std::string &prefix, int group);
void draw_cover(ImDrawList *dl, const GamePtr &g, ImVec2 a, ImVec2 b, float focus, float alpha_);

// ---------------------------------------------------------------------------
// Folder picking
// ---------------------------------------------------------------------------
static void type_folder_path() {
    std::string start = "E:\\";
    text_input::begin("Type the folder that holds your games (for example E:\\Vita)", start, [](bool ok, const std::string &t) {
        if (!ok || t.empty())
            return;
        std::wstring p = widen(t);
        if (!fsx::is_dir(p)) {
            toast("Can't find " + t);
            audio::play_sfx(Sfx::Error);
            return;
        }
        library().add_folder(p);
        toast("Added " + t);
    });
}

// Opens the system folder picker. The folder is remembered (FutureAccessList), which is
// what lets Vexel read it directly afterwards; on Xbox that's how USB drives are reached.
void pick_folder(std::function<void(const std::wstring &)> done) {
    using namespace winrt::Windows::Storage;
    using namespace winrt::Windows::Storage::Pickers;
    try {
        FolderPicker picker;
        picker.SuggestedStartLocation(PickerLocationId::ComputerFolder);
        picker.FileTypeFilter().Append(L"*");
        auto op = picker.PickSingleFolderAsync();
        op.Completed([done](winrt::Windows::Foundation::IAsyncOperation<StorageFolder> const &o, winrt::Windows::Foundation::AsyncStatus status) {
            if (status != winrt::Windows::Foundation::AsyncStatus::Completed)
                return;
            StorageFolder folder = o.GetResults();
            if (!folder)
                return;
            try {
                AccessCache::StorageApplicationPermissions::FutureAccessList().Add(folder);
            } catch (...) {
            }
            std::wstring path(folder.Path());
            post_ui([done, path] { done(path); });
        });
    } catch (...) {
        toast("The folder picker isn't available here");
    }
}

// Picks a file and copies it into `dest_dir` (used for firmware PUPs)
void pick_file_into(const std::vector<std::wstring> &exts, const std::wstring &dest_dir, std::function<void(bool, const std::wstring &)> done) {
    using namespace winrt::Windows::Storage;
    using namespace winrt::Windows::Storage::Pickers;
    try {
        FileOpenPicker picker;
        picker.SuggestedStartLocation(PickerLocationId::ComputerFolder);
        for (auto &e : exts)
            picker.FileTypeFilter().Append(e);
        auto op = picker.PickSingleFileAsync();
        op.Completed([dest_dir, done](winrt::Windows::Foundation::IAsyncOperation<StorageFile> const &o, winrt::Windows::Foundation::AsyncStatus status) {
            if (status != winrt::Windows::Foundation::AsyncStatus::Completed)
                return;
            StorageFile file = o.GetResults();
            if (!file)
                return;
            std::wstring name(file.Name());
            std::thread([file, dest_dir, name, done] {
                bool ok = false;
                try {
                    fsx::make_dirs(dest_dir);
                    StorageFolder folder = StorageFolder::GetFolderFromPathAsync(dest_dir).get();
                    file.CopyAsync(folder, name, NameCollisionOption::ReplaceExisting).get();
                    ok = true;
                } catch (...) {
                }
                post_ui([done, ok, name] { done(ok, name); });
            }).detach();
        });
    } catch (...) {
        toast("The file picker isn't available here");
    }
}

void pick_folder_and_add() {
    using namespace winrt::Windows::Storage;
    using namespace winrt::Windows::Storage::Pickers;
    try {
        FolderPicker picker;
        picker.SuggestedStartLocation(PickerLocationId::ComputerFolder);
        picker.FileTypeFilter().Append(L"*");
        picker.ViewMode(PickerViewMode::List);
        auto op = picker.PickSingleFolderAsync();
        op.Completed([](winrt::Windows::Foundation::IAsyncOperation<StorageFolder> const &o, winrt::Windows::Foundation::AsyncStatus status) {
            if (status != winrt::Windows::Foundation::AsyncStatus::Completed)
                return;
            StorageFolder folder = o.GetResults();
            if (!folder)
                return;
            try {
                AccessCache::StorageApplicationPermissions::FutureAccessList().Add(folder);
            } catch (...) {
            }
            std::wstring path(folder.Path());
            post_ui([path] {
                if (path.empty()) {
                    type_folder_path();
                    return;
                }
                library().add_folder(path);
                toast("Added " + narrow(path) + ". Installing anything new now.");
            });
        });
    } catch (...) {
        type_folder_path();
    }
}

// ---------------------------------------------------------------------------
// Per-game settings stores
// ---------------------------------------------------------------------------
static Settings &game_settings(const GamePtr &g) {
    static std::map<std::string, std::unique_ptr<Settings>> stores;
    auto &p = stores[g->title_id];
    if (!p) {
        p = std::make_unique<Settings>();
        std::wstring file = fsx::join(paths().games_cfg, widen(g->title_id + ".cfg"));
        bool existed = fsx::exists(file);
        p->load(file);
        if (!existed) {
            // Start from the current global values
            for (auto &[k, v] : settings().all())
                if (k.rfind("emu.", 0) == 0)
                    p->set(k, v);
        }
    }
    return *p;
}

// ---------------------------------------------------------------------------
// Overlay frame
// ---------------------------------------------------------------------------
static void panel(ImDrawList *dl, ImVec2 a, ImVec2 b, float t) {
    ImVec2 sz = ui::screen();
    dl->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(0, 0, 0, (int)(150 * t)));
    float lift = (1 - t) * ui::S(30);
    dl->AddRectFilled(ImVec2(a.x, a.y + lift), ImVec2(b.x, b.y + lift), ui::alpha(IM_COL32(14, 18, 40, 250), t), ui::S(28));
    dl->AddRect(ImVec2(a.x, a.y + lift), ImVec2(b.x, b.y + lift), ui::alpha(IM_COL32(255, 255, 255, 30), t), ui::S(28), ui::S(2));
}

static void draw_options(ImDrawList *dl, GamePtr g, float t) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    ImVec2 a(sz.x / 2 - ui::S(420), sz.y * 0.2f), b(sz.x / 2 + ui::S(420), sz.y * 0.82f);
    panel(dl, a, b, t);
    ui::text(dl, 32, ImVec2(a.x + ui::S(36), a.y + ui::S(30)), ui::kText, ui::ellipsize(32, g->title, b.x - a.x - ui::S(72)));
    std::vector<MenuItem> items;
    items.push_back({"Open LiveArea", "", [g] { close_overlay(); open_livearea(g); }});
    items.push_back({g->favorite ? "Remove from favorites" : "Add to favorites", "", [g] {
                         library().set_favorite(g, !g->favorite);
                         toast(g->favorite ? "Added to favorites" : "Removed from favorites");
                     }});
    items.push_back({"Game info", "", [g] { open_overlay(Overlay::Info, g); }});
    items.push_back({"Game settings", "", [g] { open_overlay(Overlay::GameSettings, g); }});
    items.push_back({"Change art", "", [g] { open_overlay(Overlay::ArtPicker, g); }});
    items.push_back({"Refresh art and info", "", [g] {
                         art::refresh(g);
                         toast("Fetching art and info again");
                     }});
    items.push_back({"Location", narrow(g->path.empty() ? g->source : g->path), nullptr});
    draw_menu_list(dl, ImVec2(a.x + ui::S(36), a.y + ui::S(100)), b.x - a.x - ui::S(72), items, st.ov_sel, true);
    draw_hints(dl, {{"A", "Select"}, {"B", "Close"}});
    if (pressed(B))
        close_overlay();
}

static void draw_info(ImDrawList *dl, GamePtr g, float t, float dt) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    ImVec2 a(ui::S(140), ui::S(kTopBar + 30)), b(sz.x - ui::S(140), sz.y - ui::S(kHintBar + 20));
    panel(dl, a, b, t);
    // Hero
    ImVec2 ha = a, hb(b.x, a.y + ui::S(360));
    std::wstring hero = art::hero(g);
    TexturePtr ht = hero.empty() ? nullptr : ui::image(hero, 1920);
    if (!ht) {
        library().ensure_livearea(g);
        if (!g->live.background.empty())
            ht = ui::image(g->live.background, 1024);
    }
    if (ht)
        ui::cover_image(dl, ht, ha, hb, ui::S(28), ui::alpha(IM_COL32_WHITE, t));
    dl->AddRectFilledMultiColor(ImVec2(ha.x, hb.y - ui::S(200)), hb, IM_COL32(14, 18, 40, 0), IM_COL32(14, 18, 40, 0), ui::alpha(IM_COL32(14, 18, 40, 255), t), ui::alpha(IM_COL32(14, 18, 40, 255), t));
    // Cover
    float cw = ui::S(260), ch = cw * 1.42f;
    ImVec2 ca(a.x + ui::S(48), hb.y - ch * 0.55f);
    draw_cover(dl, g, ca, ImVec2(ca.x + cw, ca.y + ch), 0.f, t);
    // Title and facts
    float tx = ca.x + cw + ui::S(40);
    float tw = b.x - tx - ui::S(48);
    art::Meta m = art::meta(g);
    float y = hb.y - ui::S(40);
    ImVec2 ts = ui::text_size(44, g->title, tw);
    ui::text(dl, 44, ImVec2(tx, y), ui::kText, g->title, tw);
    y += ts.y + ui::S(12);
    std::string facts;
    auto add = [&](const std::string &s) {
        if (s.empty())
            return;
        if (!facts.empty())
            facts += "   |   ";
        facts += s;
    };
    add(g->title_id.find(':') == std::string::npos ? g->title_id : "");
    add(g->app_ver.empty() ? "" : "v" + g->app_ver);
    add(m.developer);
    add(m.release);
    add(m.genres);
    ui::text(dl, 22, ImVec2(tx, y), ui::kMuted, ui::ellipsize(22, facts, tw));
    y += ui::S(44);
    float px = tx;
    auto score = [&](const char *label, int v, ImU32 col) {
        ImVec2 sa(px, y), sb(px + ui::S(150), y + ui::S(92));
        dl->AddRectFilled(sa, sb, IM_COL32(26, 33, 66, 255), ui::S(16));
        std::string num = v >= 0 ? std::to_string(v) : "-";
        ui::text(dl, 40, ImVec2(sa.x + ui::S(18), sa.y + ui::S(8)), col, num);
        ui::text(dl, 18, ImVec2(sa.x + ui::S(18), sa.y + ui::S(60)), ui::kMuted, label);
        px = sb.x + ui::S(16);
    };
    score("Critic score", m.critic, ui::kMint);
    score("Player score", m.user, ui::kAmber);
    {
        ImVec2 sa(px, y), sb(px + ui::S(300), y + ui::S(92));
        dl->AddRectFilled(sa, sb, IM_COL32(26, 33, 66, 255), ui::S(16));
        ui::text(dl, 26, ImVec2(sa.x + ui::S(18), sa.y + ui::S(14)), ui::kText, fmt_playtime(g->play_seconds));
        std::string last = "Never played";
        if (g->last_played) {
            time_t lt = (time_t)g->last_played;
            tm tmv{};
            localtime_s(&tmv, &lt);
            char buf[64];
            strftime(buf, sizeof(buf), "Last played %b %d, %Y", &tmv);
            last = buf;
        }
        ui::text(dl, 18, ImVec2(sa.x + ui::S(18), sa.y + ui::S(56)), ui::kMuted, last);
    }
    y += ui::S(124);
    // Description (scrolls with the right stick / D-pad)
    std::string desc = !m.summary.empty() ? m.summary : (art::has_igdb_keys() ? (m.failed ? "No description found for this game." : "Loading...") : "Descriptions and scores come from IGDB. Add your free IGDB keys (Twitch developer app) in Settings > Art & info.");
    float desc_top = std::max(y, ca.y + ch + ui::S(24));
    float bottom = b.y - ui::S(120);
    dl->PushClipRect(ImVec2(a.x, desc_top), ImVec2(b.x, bottom), true);
    float dh = ui::text_size(24, desc, b.x - a.x - ui::S(96)).y;
    float maxs = std::max(0.f, dh - (bottom - desc_top));
    st.ov_scroll = std::clamp(st.ov_scroll - stick_ry() * dt * ui::S(500), 0.f, maxs);
    ui::text(dl, 24, ImVec2(a.x + ui::S(48), desc_top - st.ov_scroll), IM_COL32(205, 212, 238, 255), desc, b.x - a.x - ui::S(96));
    dl->PopClipRect();

    // Buttons
    std::vector<std::pair<std::string, std::function<void()>>> btns = {
        {"Open", [g] { close_overlay(); open_livearea(g); }},
        {g->favorite ? "Unfavorite" : "Favorite", [g] { library().set_favorite(g, !g->favorite); }},
        {"Change art", [g] { open_overlay(Overlay::ArtPicker, g); }},
        {"Game settings", [g] { open_overlay(Overlay::GameSettings, g); }},
        {"Refresh info", [g] { art::refresh(g); toast("Fetching info again"); }},
    };
    st.ov_sel = std::clamp(st.ov_sel, 0, (int)btns.size() - 1);
    if (pressed(Left) && st.ov_sel > 0) {
        st.ov_sel--;
        audio::play_sfx(Sfx::Move);
    }
    if (pressed(Right) && st.ov_sel + 1 < (int)btns.size()) {
        st.ov_sel++;
        audio::play_sfx(Sfx::Move);
    }
    float bx = a.x + ui::S(48);
    for (int i = 0; i < (int)btns.size(); ++i) {
        ImVec2 bs = ui::text_size(24, btns[i].first);
        ImVec2 ba(bx, b.y - ui::S(96)), bb(bx + bs.x + ui::S(56), b.y - ui::S(36));
        bool on = i == st.ov_sel;
        dl->AddRectFilled(ba, bb, on ? ui::kCyan : IM_COL32(30, 38, 76, 255), ui::S(30));
        ui::text(dl, 24, ImVec2(ba.x + ui::S(28), ba.y + ui::S(16)), on ? ui::kDark : ui::kText, btns[i].first);
        const auto &p = pointer();
        if (p.clicked && p.x > ba.x && p.x < bb.x && p.y > ba.y && p.y < bb.y) {
            st.ov_sel = i;
            btns[i].second();
            return;
        }
        bx = bb.x + ui::S(16);
    }
    if (pressed(A)) {
        audio::play_sfx(Sfx::Select);
        btns[st.ov_sel].second();
        return;
    }
    draw_hints(dl, {{"A", "Select"}, {"B", "Close"}, {"RS", "Scroll"}});
    if (pressed(B) || pressed(Y))
        close_overlay();
}

static void draw_art_picker(ImDrawList *dl, GamePtr g, float t) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    ImVec2 a(ui::S(140), ui::S(kTopBar + 30)), b(sz.x - ui::S(140), sz.y - ui::S(kHintBar + 20));
    panel(dl, a, b, t);
    ui::text(dl, 34, ImVec2(a.x + ui::S(40), a.y + ui::S(30)), ui::kText, "Change art");
    ui::text(dl, 22, ImVec2(a.x + ui::S(40), a.y + ui::S(80)), ui::kMuted, ui::ellipsize(22, g->title, b.x - a.x - ui::S(80)));

    if (!art::has_steamgriddb_key()) {
        std::string body = "Picking art uses SteamGridDB. Get a free API key at steamgriddb.com (Profile > Preferences > API), then add it in Settings > Art & info.\n\nWithout a key, Vexel still uses the game's own icon and LiveArea art, and libretro covers when they match.";
        ui::text(dl, 24, ImVec2(a.x + ui::S(40), a.y + ui::S(140)), IM_COL32(205, 212, 238, 255), body, b.x - a.x - ui::S(80));
        draw_hints(dl, {{"A", "Add key now"}, {"B", "Close"}});
        if (pressed(A)) {
            text_input::begin("SteamGridDB API key", "", [](bool ok, const std::string &k) {
                if (ok && !k.empty()) {
                    settings().set("art.steamgriddb_key", k);
                    settings().save();
                    art::retry_all();
                    toast("Key saved");
                }
            });
        }
        if (pressed(B))
            close_overlay();
        return;
    }

    if (st.ap_stage == 0) {
        if (st.ap_matches.empty() && !st.ap_loading) {
            st.ap_loading = true;
            std::string title = g->title;
            art::search(title, [](std::vector<art::Match> m) {
                post_ui([m] {
                    state().ap_matches = m;
                    state().ap_loading = false;
                    if (m.empty())
                        toast("No matches on SteamGridDB");
                });
            });
        }
        ui::text(dl, 26, ImVec2(a.x + ui::S(40), a.y + ui::S(130)), ui::kText, st.ap_loading ? "Searching..." : "Which game is this?");
        std::vector<MenuItem> items;
        for (auto &m : st.ap_matches) {
            int id = m.id;
            items.push_back({m.name, m.year, [id, g] {
                                 auto &s = state();
                                 s.ap_match_id = id;
                                 s.ap_stage = 1;
                                 s.ap_cands.clear();
                                 s.ap_loading = false;
                                 s.ov_sel = 0;
                                 art::set_match(g, id);
                             }});
        }
        items.push_back({"Search with a different name", "", [g] {
                             text_input::begin("Search SteamGridDB", g->title, [](bool ok, const std::string &q) {
                                 if (!ok || q.empty())
                                     return;
                                 state().ap_loading = true;
                                 state().ap_matches.clear();
                                 art::search(q, [](std::vector<art::Match> m) { post_ui([m] { state().ap_matches = m; state().ap_loading = false; }); });
                             });
                         }});
        dl->PushClipRect(ImVec2(a.x, a.y + ui::S(180)), ImVec2(b.x, b.y - ui::S(20)), true);
        float off = std::max(0.f, st.ov_sel * ui::S(72) - ui::S(400));
        draw_menu_list(dl, ImVec2(a.x + ui::S(40), a.y + ui::S(190) - off), b.x - a.x - ui::S(80), items, st.ov_sel, true);
        dl->PopClipRect();
        draw_hints(dl, {{"A", "Choose"}, {"B", "Close"}});
        if (pressed(B)) {
            st.ap_matches.clear();
            close_overlay();
        }
        return;
    }

    // Stage 1: candidates
    const char *kinds[] = {"Cover", "Banner"};
    if (pressed(LT) || pressed(RT) || pressed(LB) || pressed(RB)) {
        st.ap_kind = 1 - st.ap_kind;
        st.ap_cands.clear();
        st.ap_loading = false;
        st.ov_sel = 0;
        audio::play_sfx(Sfx::Page);
    }
    float tabx = a.x + ui::S(40);
    for (int i = 0; i < 2; ++i) {
        ImVec2 ts = ui::text_size(24, kinds[i]);
        ImVec2 ta(tabx, a.y + ui::S(124)), tb(tabx + ts.x + ui::S(40), a.y + ui::S(170));
        dl->AddRectFilled(ta, tb, i == st.ap_kind ? ui::kCyan : IM_COL32(30, 38, 76, 255), ui::S(23));
        ui::text(dl, 24, ImVec2(ta.x + ui::S(20), ta.y + ui::S(10)), i == st.ap_kind ? ui::kDark : ui::kText, kinds[i]);
        tabx = tb.x + ui::S(12);
    }
    if (st.ap_cands.empty() && !st.ap_loading) {
        st.ap_loading = true;
        art::candidates(st.ap_match_id, st.ap_kind == 0 ? art::Kind::Grid : art::Kind::Hero, [](std::vector<art::Candidate> c) {
            post_ui([c] {
                state().ap_cands = c;
                if (c.empty())
                    toast("No art found for this one");
            });
        });
    }
    int count = (int)st.ap_cands.size();
    int cols = st.ap_kind == 0 ? 6 : 3;
    float gx = a.x + ui::S(40), gy = a.y + ui::S(200);
    float gw = b.x - a.x - ui::S(80);
    float gap = ui::S(20);
    float cw = (gw - gap * (cols - 1)) / cols;
    float ch = st.ap_kind == 0 ? cw * 1.5f : cw * 0.33f;
    if (count == 0)
        ui::text(dl, 24, ImVec2(gx, gy), ui::kMuted, "Loading art...");
    if (count > 0) {
        int prev = st.ov_sel;
        if (pressed(Right) && st.ov_sel + 1 < count)
            st.ov_sel++;
        if (pressed(Left) && st.ov_sel > 0)
            st.ov_sel--;
        if (pressed(Down) && st.ov_sel + cols < count)
            st.ov_sel += cols;
        if (pressed(Up) && st.ov_sel - cols >= 0)
            st.ov_sel -= cols;
        if (prev != st.ov_sel)
            audio::play_sfx(Sfx::Move);
        st.ov_sel = std::clamp(st.ov_sel, 0, count - 1);
        int row = st.ov_sel / cols;
        float scroll = std::max(0.f, row * (ch + gap) - (b.y - gy - ch - ui::S(40)) * 0.5f);
        dl->PushClipRect(ImVec2(a.x, gy - ui::S(10)), ImVec2(b.x, b.y - ui::S(10)), true);
        for (int i = 0; i < count; ++i) {
            int r = i / cols, c = i % cols;
            ImVec2 ca(gx + c * (cw + gap), gy + r * (ch + gap) - scroll), cb(ca.x + cw, ca.y + ch);
            if (cb.y < gy - ch || ca.y > b.y)
                continue;
            auto &cand = st.ap_cands[i];
            auto tex = cand.thumb_bytes.empty() ? nullptr : ui::image_from_memory(cand.url, cand.thumb_bytes, 512);
            if (tex)
                ui::cover_image(dl, tex, ca, cb, ui::S(12));
            else
                dl->AddRectFilled(ca, cb, IM_COL32(30, 38, 76, 255), ui::S(12));
            if (i == st.ov_sel)
                ui::focus_ring(dl, ca, cb, ui::S(12), 1.f);
            const auto &p = pointer();
            if (p.clicked && p.x > ca.x && p.x < cb.x && p.y > ca.y && p.y < cb.y)
                st.ov_sel = i;
        }
        dl->PopClipRect();
        if (pressed(A) || pointer().clicked) {
            auto cand = st.ap_cands[st.ov_sel];
            art::choose(g, st.ap_kind == 0 ? art::Kind::Grid : art::Kind::Hero, cand, [](bool ok) { post_ui([ok] { toast(ok ? "Art updated" : "Couldn't download that image"); }); });
            audio::play_sfx(Sfx::Select);
        }
    }
    draw_hints(dl, {{"A", "Use this"}, {"LT/RT", "Cover / Banner"}, {"B", "Back"}});
    if (pressed(B)) {
        st.ap_stage = 0;
        st.ov_sel = 0;
        audio::play_sfx(Sfx::Back);
    }
}

static void draw_game_settings(ImDrawList *dl, GamePtr g, float t) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    ImVec2 a(sz.x / 2 - ui::S(620), ui::S(kTopBar + 30)), b(sz.x / 2 + ui::S(620), sz.y - ui::S(kHintBar + 20));
    panel(dl, a, b, t);
    static int group = 0;
    const char *groups[] = {"Graphics", "Performance", "Controls"};
    ui::text(dl, 32, ImVec2(a.x + ui::S(40), a.y + ui::S(28)), ui::kText, "Game settings");
    ui::text(dl, 22, ImVec2(a.x + ui::S(40), a.y + ui::S(74)), ui::kMuted, ui::ellipsize(22, g->title, b.x - a.x - ui::S(80)));
    if (pressed(LT) || pressed(LB)) {
        group = (group + 2) % 3;
        st.ov_sel = 0;
        audio::play_sfx(Sfx::Page);
    }
    if (pressed(RT) || pressed(RB)) {
        group = (group + 1) % 3;
        st.ov_sel = 0;
        audio::play_sfx(Sfx::Page);
    }
    float tabx = a.x + ui::S(40);
    for (int i = 0; i < 3; ++i) {
        ImVec2 ts = ui::text_size(24, groups[i]);
        ImVec2 ta(tabx, a.y + ui::S(118)), tb(tabx + ts.x + ui::S(40), a.y + ui::S(164));
        dl->AddRectFilled(ta, tb, i == group ? ui::kCyan : IM_COL32(30, 38, 76, 255), ui::S(23));
        ui::text(dl, 24, ImVec2(ta.x + ui::S(20), ta.y + ui::S(10)), i == group ? ui::kDark : ui::kText, groups[i]);
        tabx = tb.x + ui::S(12);
    }
    Settings &gs = game_settings(g);
    std::vector<MenuItem> items;
    build_emu_items(items, gs, "emu.", group);
    items.push_back({"Reset to global settings", "", [g, &gs] {
                         for (auto &[k, v] : settings().all())
                             if (k.rfind("emu.", 0) == 0)
                                 gs.set(k, v);
                         gs.save();
                         toast("Using your global settings for this game");
                     }});
    float off = std::max(0.f, st.ov_sel * ui::S(72) - ui::S(440));
    dl->PushClipRect(ImVec2(a.x, a.y + ui::S(184)), ImVec2(b.x, b.y - ui::S(10)), true);
    draw_menu_list(dl, ImVec2(a.x + ui::S(40), a.y + ui::S(194) - off), b.x - a.x - ui::S(80), items, st.ov_sel, true);
    dl->PopClipRect();
    draw_hints(dl, {{"A", "Change"}, {"LT/RT", "Tabs"}, {"B", "Done"}});
    if (pressed(B) || pressed(X))
        close_overlay();
}

static void draw_folders(ImDrawList *dl, float t) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    ImVec2 a(sz.x / 2 - ui::S(560), sz.y * 0.16f), b(sz.x / 2 + ui::S(560), sz.y * 0.86f);
    panel(dl, a, b, t);
    ui::text(dl, 32, ImVec2(a.x + ui::S(40), a.y + ui::S(30)), ui::kText, "Game folders");
    ui::text(dl, 20, ImVec2(a.x + ui::S(40), a.y + ui::S(76)), ui::kMuted, "Vexel looks inside these (and a few folders deep) for games and .vpk files.");
    std::vector<MenuItem> items;
    for (auto &f : library().folders()) {
        std::wstring path = f;
        items.push_back({narrow(f), "Remove", [path] {
                             message("Remove this folder?", narrow(path) + "\n\nGames already installed stay installed.", [path] {
                                 library().remove_folder(path);
                                 toast("Folder removed");
                             });
                         }});
    }
    items.push_back({"+ Choose a folder", "", [] { pick_folder_and_add(); }});
    items.push_back({"+ Type a path", "", [] { type_folder_path(); }});
    items.push_back({"Rescan now", library().scanning() ? "Scanning..." : "", [] {
                         library().start_scan();
                         toast("Rescanning");
                     }});
    float off = std::max(0.f, st.ov_sel * ui::S(72) - ui::S(360));
    dl->PushClipRect(ImVec2(a.x, a.y + ui::S(110)), ImVec2(b.x, b.y - ui::S(10)), true);
    draw_menu_list(dl, ImVec2(a.x + ui::S(40), a.y + ui::S(120) - off), b.x - a.x - ui::S(80), items, st.ov_sel, true);
    dl->PopClipRect();
    draw_hints(dl, {{"A", "Select"}, {"B", "Close"}});
    if (pressed(B))
        close_overlay();
}

// In-game quick menu (View + Menu while playing). Preview available from Settings.
static void draw_quick_menu(ImDrawList *dl, float t, float dt) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    bool live = emu::running();
    dl->AddRectFilled(ImVec2(0, 0), sz, ui::alpha(IM_COL32(4, 6, 14, 255), 0.55f * t));
    if (!live)
        ui::text_centered(dl, 26, ImVec2(sz.x * 0.62f, sz.y * 0.5f), ui::alpha(ui::kMuted, t), "(The paused game shows here)");
    float slide = (1 - ui::ease_out(t)) * ui::S(480);
    ImVec2 a(ui::S(48) - slide, ui::S(48)), b(ui::S(620) - slide, sz.y - ui::S(48));
    dl->AddRectFilled(a, b, ui::alpha(IM_COL32(12, 16, 34, 245), t), ui::S(28));
    ui::text(dl, 32, ImVec2(a.x + ui::S(36), a.y + ui::S(30)), ui::kText, live ? "Paused" : "In-game menu (preview)");
    static int slot = 1;
    static bool customize = false;
    struct Q {
        const char *id;
        MenuItem item;
    };
    auto need_game = [] { toast("Works while a game is running"); };
    std::vector<Q> all = {
        {"resume", {"Resume", "", [live] { if (live) emu::pause(false); close_overlay(); }}},
        {"save", {"Save state", "Slot " + std::to_string(slot), [live, need_game] { if (!live || !emu::save_state(slot)) need_game(); else toast("Saved to slot " + std::to_string(slot)); }, [](int d) { slot = std::clamp(slot + d, 1, 9); }}},
        {"load", {"Load state", "Slot " + std::to_string(slot), [live, need_game] { if (!live || !emu::load_state(slot)) need_game(); }, [](int d) { slot = std::clamp(slot + d, 1, 9); }}},
        {"shot", {"Screenshot", "Saves to " + narrow(fsx::filename(paths().screenshots)), [live, need_game] { std::wstring p; if (!live || !emu::screenshot(p)) need_game(); else toast("Saved " + narrow(p)); }}},
        {"upscaler", {"Upscaler", "", nullptr}},
        {"res", {"Internal resolution", "", nullptr}},
        {"overlay", {"Performance overlay", "", nullptr}},
        {"music", {"Next menu song", "", [] { audio::next_track(); }}},
        {"settings", {"Game settings", "", [] { if (state().target) open_overlay(Overlay::GameSettings, state().target); else toast("Open this from a game"); }}},
        {"exit", {"Exit game", "", [live] { if (live) emu::stop(); close_overlay(); audio::set_menu_active(true); }}},
    };
    // Bind the quick settings to the live values
    auto cyc = [](const char *key, int n, int def) {
        return [key, n, def](int d) {
            int v = (settings().get_int(key, def) + d + n) % n;
            settings().set_int(key, v);
            settings().save();
        };
    };
    static const char *ups[] = {"Bilinear", "Nearest", "FSR 1", "FSR 1 + sharpen"};
    static const char *res[] = {"1x", "2x", "3x", "4x"};
    static const char *ov[] = {"Off", "FPS", "Full"};
    for (auto &q : all) {
        if (!strcmp(q.id, "upscaler")) {
            q.item.value = ups[std::clamp(settings().get_int("emu.upscaler", 2), 0, 3)];
            q.item.on_lr = cyc("emu.upscaler", 4, 2);
        } else if (!strcmp(q.id, "res")) {
            q.item.value = res[std::clamp(settings().get_int("emu.resolution", 0), 0, 3)];
            q.item.on_lr = cyc("emu.resolution", 4, 0);
        } else if (!strcmp(q.id, "overlay")) {
            q.item.value = ov[std::clamp(settings().get_int("emu.overlay", 0), 0, 2)];
            q.item.on_lr = cyc("emu.overlay", 3, 0);
        }
    }
    std::vector<MenuItem> items;
    for (auto &q : all) {
        bool hidden = settings().get_bool(std::string("qm.hide.") + q.id, false);
        if (customize) {
            MenuItem m = q.item;
            std::string id = q.id;
            m.value = hidden ? "Hidden" : "Shown";
            m.on_lr = nullptr;
            m.on_a = [id] {
                std::string k = "qm.hide." + id;
                settings().set_bool(k, !settings().get_bool(k, false));
                settings().save();
            };
            if (id == "resume" || id == "exit")
                m.enabled = false; // always there
            items.push_back(m);
        } else if (!hidden) {
            items.push_back(q.item);
        }
    }
    draw_menu_list(dl, ImVec2(a.x + ui::S(30), a.y + ui::S(100)), b.x - a.x - ui::S(60), items, st.ov_sel, true, 58.f);

    // Performance card
    ImVec2 pa(sz.x - ui::S(460), ui::S(48)), pb(sz.x - ui::S(48), ui::S(240));
    dl->AddRectFilled(pa, pb, ui::alpha(IM_COL32(12, 16, 34, 235), t), ui::S(22));
    ui::text(dl, 18, ImVec2(pa.x + ui::S(28), pa.y + ui::S(22)), ui::kMuted, "PERFORMANCE");
    auto s = emu::stats();
    char fps[32], ms[32], ram[64];
    snprintf(fps, sizeof(fps), live ? "%.0f" : "-", s.fps);
    snprintf(ms, sizeof(ms), live ? "%.1f ms" : "-", s.frame_ms);
    snprintf(ram, sizeof(ram), live ? "RAM %llu MB" : "RAM -", (unsigned long long)s.ram_mb);
    ui::text(dl, 48, ImVec2(pa.x + ui::S(28), pa.y + ui::S(56)), ui::kMint, fps);
    ui::text(dl, 18, ImVec2(pa.x + ui::S(28), pa.y + ui::S(118)), ui::kMuted, "FPS");
    ui::text(dl, 34, ImVec2(pa.x + ui::S(180), pa.y + ui::S(66)), ui::kText, ms);
    ui::text(dl, 22, ImVec2(pa.x + ui::S(28), pa.y + ui::S(150)), IM_COL32(185, 194, 230, 255), ram);
    (void)dt;
    draw_hints(dl, {{"A", customize ? "Show / hide" : "Select"}, {"X", customize ? "Done" : "Customize"}, {"B", "Resume"}});
    if (pressed(X)) {
        customize = !customize;
        st.ov_sel = 0;
        audio::play_sfx(Sfx::Select);
    }
    if (pressed(B)) {
        customize = false;
        if (live)
            emu::pause(false);
        close_overlay();
    }
}

static void draw_message(ImDrawList *dl, float t) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    float w = ui::S(900);
    ImVec2 bs = ui::text_size(24, st.message_body, w - ui::S(80));
    ImVec2 a(sz.x / 2 - w / 2, sz.y / 2 - (bs.y + ui::S(220)) / 2), b(sz.x / 2 + w / 2, sz.y / 2 + (bs.y + ui::S(220)) / 2);
    panel(dl, a, b, t);
    ui::text(dl, 32, ImVec2(a.x + ui::S(40), a.y + ui::S(32)), ui::kText, st.message_title);
    ui::text(dl, 24, ImVec2(a.x + ui::S(40), a.y + ui::S(90)), IM_COL32(205, 212, 238, 255), st.message_body, w - ui::S(80));
    if (st.message_ok)
        draw_hints(dl, {{"A", "OK"}, {"B", "Cancel"}});
    else
        draw_hints(dl, {{"A", "OK"}});
    if (pressed(A) || pointer().clicked) {
        auto ok = st.message_ok;
        st.message_ok = nullptr;
        close_overlay();
        if (ok)
            ok();
    } else if (pressed(B)) {
        st.message_ok = nullptr;
        close_overlay();
    }
}

void draw_overlay(ImDrawList *dl, float dt) {
    auto &st = state();
    st.overlay_anim = std::min(1.f, st.overlay_anim + dt * 6.f);
    float t = ui::ease_out(st.overlay_anim);
    GamePtr g = st.target;
    switch (st.overlay) {
    case Overlay::Options:
        if (g)
            draw_options(dl, g, t);
        break;
    case Overlay::Info:
        if (g)
            draw_info(dl, g, t, dt);
        break;
    case Overlay::ArtPicker:
        if (g)
            draw_art_picker(dl, g, t);
        break;
    case Overlay::GameSettings:
        if (g)
            draw_game_settings(dl, g, t);
        break;
    case Overlay::Folders: draw_folders(dl, t); break;
    case Overlay::QuickMenu: draw_quick_menu(dl, t, dt); break;
    case Overlay::Message: draw_message(dl, t); break;
    default: break;
    }
    if (st.overlay != Overlay::ArtPicker) {
        st.ap_stage = 0;
        st.ap_matches.clear();
        st.ap_cands.clear();
        st.ap_loading = false;
    }
    consume(); // overlays own the input this frame
}

} // namespace vexel::shell
