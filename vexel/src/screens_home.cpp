#include "audio.h"
#include "background.h"
#include "input.h"
#include "settings.h"
#include "shell.h"

using namespace vexel::input;

namespace vexel::shell {

void pick_folder_and_add(); // screens_misc.cpp

static ImU32 bubble_tint(const std::string &id) {
    uint32_t h = 2166136261u;
    for (char c : id)
        h = (h ^ (uint8_t)c) * 16777619u;
    static const ImU32 tints[] = {IM_COL32(58, 92, 170, 255), IM_COL32(150, 60, 120, 255), IM_COL32(40, 130, 120, 255), IM_COL32(120, 90, 200, 255), IM_COL32(190, 120, 40, 255), IM_COL32(60, 120, 60, 255)};
    return tints[h % 6];
}

static std::string initials(const std::string &title) {
    std::string out;
    bool start = true;
    for (char c : title) {
        if (isalnum((unsigned char)c) && start) {
            out += (char)toupper((unsigned char)c);
            if (out.size() >= 3)
                break;
        }
        start = !isalnum((unsigned char)c);
    }
    return out.empty() ? "?" : out;
}

void draw_bubble(ImDrawList *dl, const GamePtr &g, ImVec2 c, float r, float focus, float alpha_) {
    // Shadow
    dl->AddCircleFilled(ImVec2(c.x, c.y + ui::S(8)), r, ui::alpha(IM_COL32(0, 0, 0, 90), alpha_), 64);
    auto tex = ui::image(g->icon(), 256);
    if (tex) {
        ui::circle_image(dl, tex, c, r, ui::alpha(IM_COL32_WHITE, alpha_));
    } else {
        dl->AddCircleFilled(c, r, ui::alpha(bubble_tint(g->title_id), alpha_), 64);
        ui::text_centered(dl, 40 * (r / ui::S(92)), c, ui::alpha(IM_COL32(255, 255, 255, 220), alpha_), initials(g->title));
    }
    // Glossy rim like the Vita bubbles
    dl->AddCircle(c, r, ui::alpha(IM_COL32(255, 255, 255, 60), alpha_), 64, ui::S(2));
    if (focus > 0.01f) {
        float pulse = 0.5f + 0.5f * (float)std::sin(ui::now() * 4.0);
        dl->AddCircle(c, r + ui::S(7), ui::alpha(ui::kCyan, focus * alpha_), 72, ui::S(5));
        dl->AddCircle(c, r + ui::S(16), ui::alpha(ui::kCyan, 0.25f * focus * alpha_ * (0.6f + 0.4f * pulse)), 72, ui::S(4));
    }
    // Badges
    if (g->favorite) {
        ImVec2 b(c.x + r * 0.72f, c.y - r * 0.72f);
        dl->AddCircleFilled(b, ui::S(18), ui::alpha(ui::kPink, alpha_));
        float hs = ui::S(7);
        dl->AddCircleFilled(ImVec2(b.x - hs * 0.55f, b.y - hs * 0.25f), hs * 0.62f, ui::alpha(ui::kDark, alpha_));
        dl->AddCircleFilled(ImVec2(b.x + hs * 0.55f, b.y - hs * 0.25f), hs * 0.62f, ui::alpha(ui::kDark, alpha_));
        dl->AddTriangleFilled(ImVec2(b.x - hs * 1.15f, b.y - hs * 0.05f), ImVec2(b.x + hs * 1.15f, b.y - hs * 0.05f), ImVec2(b.x, b.y + hs * 1.1f), ui::alpha(ui::kDark, alpha_));
    }
    if (g->state == GameState::Installing || g->state == GameState::NeedsInstall) {
        dl->AddCircleFilled(c, r, ui::alpha(IM_COL32(0, 0, 0, 140), alpha_), 64);
        float p = std::clamp(g->progress, 0.f, 1.f);
        dl->PathArcTo(c, r - ui::S(10), -1.5708f, -1.5708f + 6.2832f * std::max(0.03f, p), 64);
        dl->PathStroke(ui::alpha(ui::kMint, alpha_), 0, ui::S(8));
        ui::text_centered(dl, 24, c, ui::alpha(ui::kText, alpha_), std::to_string((int)(p * 100)) + "%");
    } else if (g->state == GameState::NeedsDecrypt) {
        ImVec2 b(c.x + r * 0.72f, c.y + r * 0.72f);
        dl->AddCircleFilled(b, ui::S(18), ui::alpha(ui::kAmber, alpha_));
        ui::text_centered(dl, 20, b, ui::alpha(ui::kDark, alpha_), "E");
    } else if (g->state == GameState::Broken) {
        ImVec2 b(c.x + r * 0.72f, c.y + r * 0.72f);
        dl->AddCircleFilled(b, ui::S(18), ui::alpha(IM_COL32(255, 90, 90, 255), alpha_));
        ui::text_centered(dl, 22, b, ui::alpha(ui::kDark, alpha_), "!");
    }
}

void draw_home(ImDrawList *dl, float dt, bool focused, float alpha_) {
    auto &st = state();
    auto &list = st.home_list;
    ImVec2 sz = ui::screen();

    if (list.empty()) {
        ImVec2 c(sz.x / 2, sz.y * 0.48f);
        ImVec2 a(c.x - ui::S(520), c.y - ui::S(200)), b(c.x + ui::S(520), c.y + ui::S(200));
        dl->AddRectFilled(a, b, ui::alpha(ui::kPanel, alpha_), ui::S(28));
        bool scanning = library().scanning();
        ui::text_centered(dl, 44, ImVec2(c.x, a.y + ui::S(80)), ui::alpha(ui::kText, alpha_), scanning ? "Looking for games..." : "Let's add your games");
        std::string body = "Point Vexel at the folder on your drive that holds your Vita games (folders with sce_sys inside, or .vpk files). They're installed right away so they're ready when you are.";
        ImVec2 bs = ui::text_size(24, body, ui::S(900));
        ui::text(dl, 24, ImVec2(c.x - bs.x / 2, a.y + ui::S(140)), ui::alpha(ui::kMuted, alpha_), body, ui::S(900));
        ImVec2 ba(c.x - ui::S(190), b.y - ui::S(110)), bb(c.x + ui::S(190), b.y - ui::S(40));
        dl->AddRectFilled(ba, bb, ui::alpha(ui::kCyan, alpha_), ui::S(35));
        ui::text_centered(dl, 28, ImVec2(c.x, (ba.y + bb.y) / 2), ui::kDark, "Add a games folder");
        if (focused && (pressed(A) || (pointer().clicked && pointer().x > ba.x && pointer().x < bb.x && pointer().y > ba.y && pointer().y < bb.y))) {
            audio::play_sfx(Sfx::Select);
            pick_folder_and_add();
        }
        if (focused)
            draw_hints(dl, {{"A", "Add folder"}, {"LB/RB", "Pages"}, {"Menu", "Settings"}});
        return;
    }

    // Vita style: two staggered rows of bubbles per page, pages stack vertically
    const int per_row = 5;
    const int per_page = per_row * 2;
    int count = (int)list.size();
    st.home_sel = std::clamp(st.home_sel, 0, count - 1);

    if (focused) {
        int prev = st.home_sel;
        int row = (st.home_sel % per_page) / per_row;
        if (pressed(Right) && st.home_sel + 1 < count)
            st.home_sel++;
        if (pressed(Left) && st.home_sel > 0)
            st.home_sel--;
        if (pressed(Down)) {
            int n = st.home_sel + per_row;
            if (n < count)
                st.home_sel = n;
            else if (row == 0 && (st.home_sel / per_page) * per_page + per_row < count)
                st.home_sel = count - 1;
        }
        if (pressed(Up) && st.home_sel - per_row >= 0)
            st.home_sel -= per_row;
        if (st.home_sel != prev)
            audio::play_sfx(Sfx::Move);
        GamePtr g = list[st.home_sel];
        if (pressed(A))
            open_livearea(g);
        if (pressed(Y))
            open_overlay(Overlay::Info, g);
        if (pressed(X))
            open_overlay(Overlay::Options, g);
    }
    st.home_page = st.home_sel / per_page;
    st.home_scroll = ui::approach(st.home_scroll, (float)st.home_page, 10.f, dt);
    background::set_accent_shift((float)(st.home_sel % per_row) / (per_row - 1));

    float top = ui::S(kTopBar), bottom = sz.y - ui::S(kHintBar);
    float page_h = bottom - top;
    float r = ui::S(92);
    float spacing = ui::S(300);
    float row_y[2] = {top + page_h * 0.30f, top + page_h * 0.66f};
    float x0 = sz.x / 2 - spacing * (per_row - 1) / 2 - spacing * 0.25f;
    const auto &ptr = pointer();

    for (int i = 0; i < count; ++i) {
        int page = i / per_page;
        float pf = page - st.home_scroll;
        if (std::fabs(pf) > 1.2f)
            continue;
        int in = i % per_page;
        int row = in / per_row, col = in % per_row;
        ImVec2 c(x0 + col * spacing + (row == 1 ? spacing * 0.5f : 0.f), row_y[row] + pf * page_h);
        // Gentle float
        c.y += std::sin((float)ui::now() * 1.2f + i * 0.9f) * ui::S(4);
        bool sel = i == st.home_sel;
        float &f = ui::anim("hb" + list[i]->title_id);
        f = ui::approach(f, sel && focused ? 1.f : 0.f, 16.f, dt);
        float rr = r * (1.f + 0.12f * f);
        float pa = alpha_ * (1.f - std::min(1.f, std::fabs(pf)));
        // Mouse
        if (ptr.active && std::hypot(ptr.x - c.x, ptr.y - c.y) < rr) {
            if (ptr.moved && st.home_sel != i) {
                st.home_sel = i;
                audio::play_sfx(Sfx::Move);
            }
            if (ptr.clicked && focused)
                open_livearea(list[i]);
            if (ptr.right_clicked && focused)
                open_overlay(Overlay::Options, list[i]);
        }
        draw_bubble(dl, list[i], c, rr, f, pa);
        std::string name = ui::ellipsize(22, list[i]->short_title, spacing - ui::S(30));
        ImVec2 ns = ui::text_size(22, name);
        ui::text_shadow(dl, 22, ImVec2(c.x - ns.x / 2, c.y + rr + ui::S(14)), ui::alpha(sel ? ui::kText : IM_COL32(220, 226, 250, 230), pa), name);
    }
    if (ptr.wheel != 0 && focused) {
        st.home_sel = std::clamp(st.home_sel - (int)ptr.wheel * per_page, 0, count - 1);
    }

    // Page dots
    int pages = (count + per_page - 1) / per_page;
    if (pages > 1) {
        float dy = ui::S(28);
        float y0 = (top + bottom) / 2 - dy * (pages - 1) / 2;
        for (int p = 0; p < pages; ++p) {
            ImVec2 c(sz.x - ui::S(56), y0 + p * dy);
            bool on = p == st.home_page;
            dl->AddCircleFilled(c, ui::S(on ? 9 : 6), ui::alpha(on ? ui::kCyan : IM_COL32(90, 100, 150, 255), alpha_));
        }
    }

    if (focused) {
        GamePtr g = list[st.home_sel];
        // Selected game strip
        std::string line = g->title;
        std::string sub = (g->title_id.find(':') == std::string::npos ? g->title_id + "  |  " : std::string()) + fmt_playtime(g->play_seconds);
        ImVec2 ls = ui::text_size(30, line), ss = ui::text_size(22, sub);
        float w = std::max(ls.x, ss.x) + ui::S(64);
        ImVec2 a(sz.x / 2 - w / 2, bottom - ui::S(140)), b(sz.x / 2 + w / 2, bottom - ui::S(40));
        dl->AddRectFilled(a, b, ui::alpha(IM_COL32(5, 7, 16, 170), alpha_), ui::S(20));
        ui::text(dl, 30, ImVec2(sz.x / 2 - ls.x / 2, a.y + ui::S(14)), ui::alpha(ui::kText, alpha_), line);
        ui::text(dl, 22, ImVec2(sz.x / 2 - ss.x / 2, a.y + ui::S(58)), ui::alpha(ui::kMuted, alpha_), sub);
        if (st.open_live.empty())
            draw_hints(dl, {{"A", "Open"}, {"Y", "Info"}, {"X", "Options"}, {"LB/RB", "Pages"}, {"View", "Next song"}});
        else
            draw_hints(dl, {{"A", "Open"}, {"Y", "Info"}, {"X", "Options"}, {"LT/RT", "Open apps"}, {"LB/RB", "Pages"}});
    }
}

} // namespace vexel::shell
