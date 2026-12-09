#include "audio.h"
#include "input.h"
#include "settings.h"
#include "shell.h"

using namespace vexel::input;

namespace vexel::shell {

void draw_bubble(ImDrawList *dl, const GamePtr &g, ImVec2 c, float r, float focus, float alpha_);
void pick_folder_and_add();

static const char *kFilters[] = {"All", "Favorites", "Recently played", "Homebrew"};
static const char *kSorts[] = {"A-Z", "Last played", "Most played", "Title ID"};

void draw_cover(ImDrawList *dl, const GamePtr &g, ImVec2 a, ImVec2 b, float focus, float alpha_) {
    ImU32 white = ui::alpha(IM_COL32_WHITE, alpha_);
    float rr = ui::S(14);
    dl->AddRectFilled(ImVec2(a.x, a.y + ui::S(10)), ImVec2(b.x, b.y + ui::S(10)), ui::alpha(IM_COL32(0, 0, 0, 90), alpha_), rr);
    std::wstring cov = art::cover(g);
    TexturePtr tex = cov.empty() ? nullptr : ui::image(cov, 512);
    if (tex) {
        ui::cover_image(dl, tex, a, b, rr, white);
    } else {
        // Built-in look: the LiveArea background (or icon) on a tinted card
        dl->AddRectFilledMultiColor(a, b, ui::alpha(IM_COL32(40, 52, 110, 255), alpha_), ui::alpha(IM_COL32(70, 50, 120, 255), alpha_), ui::alpha(IM_COL32(16, 20, 44, 255), alpha_), ui::alpha(IM_COL32(16, 20, 44, 255), alpha_));
        auto icon = ui::image(g->icon(), 256);
        float r = (b.x - a.x) * 0.3f;
        ImVec2 c((a.x + b.x) / 2, a.y + (b.y - a.y) * 0.38f);
        if (icon)
            ui::circle_image(dl, icon, c, r, white);
        std::string t = ui::ellipsize(20, g->title, (b.x - a.x) - ui::S(24));
        ImVec2 ts = ui::text_size(20, t, (b.x - a.x) - ui::S(24));
        ui::text(dl, 20, ImVec2(a.x + ui::S(12), b.y - ts.y - ui::S(16)), ui::alpha(ui::kText, alpha_), t, (b.x - a.x) - ui::S(24));
    }
    if (g->favorite) {
        ImVec2 c(b.x - ui::S(22), a.y + ui::S(22));
        dl->AddCircleFilled(c, ui::S(14), ui::alpha(ui::kPink, alpha_));
    }
    if (g->state != GameState::Ready) {
        const char *lbl = state_label(*g);
        ui::pill(dl, ImVec2(a.x + ui::S(10), a.y + ui::S(10)), 16, lbl, ui::alpha(g->state == GameState::NeedsDecrypt ? ui::kAmber : ui::kPink, alpha_), ui::kDark);
    }
    if (focus > 0.01f)
        ui::focus_ring(dl, a, b, rr, focus * alpha_);
}

void draw_library(ImDrawList *dl, float dt, bool focused, float alpha_) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    auto list = library().sorted((SortMode)st.lib_sort, settings().get_bool("library.favorites_first", false), st.lib_filter);
    int count = (int)list.size();

    float left = ui::S(64), top = ui::S(kTopBar + 28);
    float panel_w = ui::S(600);
    float grid_w = sz.x - left - panel_w - ui::S(64);

    // Header
    ui::text(dl, 44, ImVec2(left, top), ui::alpha(ui::kText, alpha_), "Library");
    std::string sub = std::to_string(library().games().size()) + " titles" + (library().scanning() ? "  -  scanning..." : "");
    ui::text(dl, 22, ImVec2(left + ui::text_size(44, "Library").x + ui::S(20), top + ui::S(18)), ui::alpha(ui::kMuted, alpha_), sub);

    // Chips: filters, sort, add folder
    std::vector<std::string> chips;
    for (auto f : kFilters)
        chips.push_back(f);
    chips.push_back(std::string("Sort: ") + kSorts[st.lib_sort]);
    chips.push_back("+ Folders");
    float cx = left, cy = top + ui::S(70);
    for (int i = 0; i < (int)chips.size(); ++i) {
        ImVec2 ts = ui::text_size(22, chips[i]);
        ImVec2 a(cx, cy), b(cx + ts.x + ui::S(36), cy + ui::S(48));
        bool active = (i < 4 && st.lib_filter == i);
        bool hot = focused && st.lib_on_chips && st.lib_chip == i;
        dl->AddRectFilled(a, b, ui::alpha(active ? ui::kCyan : IM_COL32(26, 33, 66, 255), alpha_), ui::S(24));
        ui::text(dl, 22, ImVec2(a.x + ui::S(18), a.y + ui::S(12)), ui::alpha(active ? ui::kDark : ui::kText, alpha_), chips[i]);
        if (hot)
            ui::focus_ring(dl, a, b, ui::S(24), 1.f);
        const auto &p = pointer();
        if (focused && p.clicked && p.x > a.x && p.x < b.x && p.y > a.y && p.y < b.y) {
            st.lib_chip = i;
            st.lib_on_chips = true;
            if (i < 4)
                st.lib_filter = i;
            else if (i == 4)
                st.lib_sort = (st.lib_sort + 1) % 4;
            else
                open_overlay(Overlay::Folders);
            audio::play_sfx(Sfx::Select);
        }
        cx = b.x + ui::S(12);
    }

    // Grid
    const int cols = 6;
    float gap = ui::S(26);
    float cw = (grid_w - gap * (cols - 1)) / cols;
    float ch = cw * 1.42f;
    float gy0 = cy + ui::S(80);
    float view_h = sz.y - ui::S(kHintBar) - gy0;

    if (count == 0) {
        std::string msg = st.lib_filter == 0 ? "No games yet. Choose \"+ Folders\" to add the folder with your games." : "Nothing here with this filter.";
        ui::text(dl, 26, ImVec2(left, gy0 + ui::S(20)), ui::alpha(ui::kMuted, alpha_), msg, grid_w);
        if (focused && st.lib_filter == 0 && pressed(A))
            pick_folder_and_add();
    }
    st.lib_sel = std::clamp(st.lib_sel, 0, std::max(0, count - 1));

    if (focused) {
        if (st.lib_on_chips) {
            int prev = st.lib_chip;
            if (pressed(Left))
                st.lib_chip = std::max(0, st.lib_chip - 1);
            if (pressed(Right))
                st.lib_chip = std::min((int)chips.size() - 1, st.lib_chip + 1);
            if (prev != st.lib_chip)
                audio::play_sfx(Sfx::Move);
            if (pressed(A)) {
                if (st.lib_chip < 4)
                    st.lib_filter = st.lib_chip;
                else if (st.lib_chip == 4)
                    st.lib_sort = (st.lib_sort + 1) % 4;
                else
                    open_overlay(Overlay::Folders);
                st.lib_sel = 0;
                audio::play_sfx(Sfx::Select);
            }
            if ((pressed(Down) || pressed(B)) && count > 0) {
                st.lib_on_chips = false;
                audio::play_sfx(Sfx::Move);
            }
        } else if (count > 0) {
            int prev = st.lib_sel;
            if (pressed(Right) && st.lib_sel + 1 < count)
                st.lib_sel++;
            if (pressed(Left) && st.lib_sel % cols > 0)
                st.lib_sel--;
            if (pressed(Down) && st.lib_sel + cols < count)
                st.lib_sel += cols;
            else if (pressed(Down) && st.lib_sel / cols < (count - 1) / cols)
                st.lib_sel = count - 1;
            if (pressed(Up)) {
                if (st.lib_sel - cols >= 0)
                    st.lib_sel -= cols;
                else {
                    st.lib_on_chips = true;
                    st.lib_chip = st.lib_filter;
                }
            }
            if (prev != st.lib_sel)
                audio::play_sfx(Sfx::Move);
            GamePtr g = list[st.lib_sel];
            if (pressed(A))
                open_livearea(g);
            if (pressed(Y))
                open_overlay(Overlay::Info, g);
            if (pressed(X))
                open_overlay(Overlay::Options, g);
        }
    }

    // Scroll to keep the selection in view
    int row = st.lib_sel / cols;
    float target = std::max(0.f, row * (ch + gap + ui::S(10)) - view_h * 0.3f);
    st.lib_scroll = ui::approach(st.lib_scroll, target, 12.f, dt);
    const auto &ptr = pointer();
    if (focused && ptr.wheel != 0)
        st.lib_sel = std::clamp(st.lib_sel - (int)ptr.wheel * cols, 0, std::max(0, count - 1));

    dl->PushClipRect(ImVec2(0, gy0 - ui::S(20)), ImVec2(left + grid_w + ui::S(20), sz.y - ui::S(kHintBar) + ui::S(10)), true);
    for (int i = 0; i < count; ++i) {
        int r = i / cols, c = i % cols;
        ImVec2 a(left + c * (cw + gap), gy0 + r * (ch + gap + ui::S(10)) - st.lib_scroll);
        if (a.y > sz.y || a.y + ch < gy0 - ui::S(40))
            continue;
        ImVec2 b(a.x + cw, a.y + ch);
        bool sel = focused && !st.lib_on_chips && i == st.lib_sel;
        float &f = ui::anim("lc" + list[i]->title_id);
        f = ui::approach(f, sel ? 1.f : 0.f, 16.f, dt);
        float grow = ui::S(8) * f;
        if (ptr.active && ptr.x > a.x && ptr.x < b.x && ptr.y > a.y && ptr.y < b.y && focused) {
            if (ptr.moved && st.lib_sel != i) {
                st.lib_sel = i;
                st.lib_on_chips = false;
            }
            if (ptr.clicked)
                open_livearea(list[i]);
            if (ptr.right_clicked)
                open_overlay(Overlay::Options, list[i]);
        }
        draw_cover(dl, list[i], ImVec2(a.x - grow, a.y - grow), ImVec2(b.x + grow, b.y + grow), f, alpha_);
    }
    dl->PopClipRect();

    // Info panel for the selected game
    if (count > 0) {
        GamePtr g = list[st.lib_sel];
        ImVec2 pa(sz.x - panel_w - ui::S(32), ui::S(kTopBar + 24)), pb(sz.x - ui::S(32), sz.y - ui::S(kHintBar + 12));
        dl->AddRectFilled(pa, pb, ui::alpha(IM_COL32(12, 16, 36, 225), alpha_), ui::S(24));
        ImVec2 ha(pa.x, pa.y), hb(pb.x, pa.y + ui::S(300));
        std::wstring hero = art::hero(g);
        TexturePtr ht = hero.empty() ? nullptr : ui::image(hero, 1280);
        if (!ht) {
            library().ensure_livearea(g);
            if (!g->live.background.empty())
                ht = ui::image(g->live.background, 1024);
        }
        if (ht)
            ui::cover_image(dl, ht, ha, hb, ui::S(24), ui::alpha(IM_COL32_WHITE, alpha_));
        else
            dl->AddRectFilled(ha, hb, ui::alpha(IM_COL32(30, 38, 80, 255), alpha_), ui::S(24));
        dl->AddRectFilledMultiColor(ImVec2(ha.x, hb.y - ui::S(120)), hb, IM_COL32(12, 16, 36, 0), IM_COL32(12, 16, 36, 0), ui::alpha(IM_COL32(12, 16, 36, 255), alpha_), ui::alpha(IM_COL32(12, 16, 36, 255), alpha_));
        float y = hb.y - ui::S(30);
        float pw = panel_w - ui::S(56);
        ImVec2 ts = ui::text_size(32, g->title, pw);
        ui::text(dl, 32, ImVec2(pa.x + ui::S(28), y), ui::alpha(ui::kText, alpha_), g->title, pw);
        y += ts.y + ui::S(12);
        art::Meta m = art::meta(g);
        float px = pa.x + ui::S(28);
        auto chip = [&](const std::string &s, ImU32 col) {
            ImVec2 cs = ui::text_size(20, s);
            ui::pill(dl, ImVec2(px, y), 20, s, ui::alpha(IM_COL32(30, 38, 76, 255), alpha_), ui::alpha(col, alpha_));
            px += cs.x + ui::S(36);
        };
        if (m.critic >= 0)
            chip("Critics " + std::to_string(m.critic), ui::kMint);
        if (m.user >= 0)
            chip("Players " + std::to_string(m.user), ui::kAmber);
        chip(g->title_id.find(':') == std::string::npos ? g->title_id : "New", ui::kMuted);
        y += ui::S(50);
        std::string line = fmt_playtime(g->play_seconds);
        if (!m.genres.empty())
            line += "  |  " + m.genres;
        ui::text(dl, 20, ImVec2(pa.x + ui::S(28), y), ui::alpha(ui::kMuted, alpha_), ui::ellipsize(20, line, pw));
        y += ui::S(40);
        std::string desc = m.summary;
        if (desc.empty())
            desc = m.loaded || m.failed ? (art::has_igdb_keys() ? "No description found." : "Add free IGDB keys in Settings > Art & info to see descriptions and review scores.") : "Loading info...";
        float max_h = pb.y - y - ui::S(24);
        // Trim the description to fit
        while (ui::text_size(21, desc, pw).y > max_h && desc.size() > 20)
            desc = desc.substr(0, desc.size() * 9 / 10) + "...";
        ui::text(dl, 21, ImVec2(pa.x + ui::S(28), y), ui::alpha(IM_COL32(200, 208, 236, 255), alpha_), desc, pw);
    }

    if (focused)
        draw_hints(dl, {{"A", "Open"}, {"Y", "Info"}, {"X", "Options"}, {"LB/RB", "Pages"}});
}

} // namespace vexel::shell
