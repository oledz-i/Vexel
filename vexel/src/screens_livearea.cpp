#include "audio.h"
#include "input.h"
#include "settings.h"
#include "shell.h"

using namespace vexel::input;

namespace vexel::shell {

// Place an item inside its frame the way the Vita does (align/valign + x/y nudges).
static void place(const LiveItemPart &part, const TexturePtr &tex, const LiveLayoutFrame &fr, float &x, float &y, float &w, float &h) {
    w = tex ? (float)tex->width : fr.w;
    h = tex ? (float)tex->height : fr.h;
    if (w > fr.w) {
        h *= fr.w / w;
        w = fr.w;
    }
    if (h > fr.h) {
        w *= fr.h / h;
        h = fr.h;
    }
    x = fr.x + (fr.w - w) / 2;
    y = fr.y + (fr.h - h) / 2;
    if (part.align == "left")
        x = fr.x;
    else if (part.align == "right")
        x = fr.x + fr.w - w;
    if (part.valign == "top")
        y = fr.y;
    else if (part.valign == "bottom")
        y = fr.y + fr.h - h;
    if (part.has_x)
        x += (float)part.x;
    if (part.has_y)
        y -= (float)part.y;
    x = std::clamp(x, fr.x, fr.x + fr.w - w);
    y = std::clamp(y, fr.y, fr.y + fr.h - h);
}

static size_t cycle_index(const LiveFrame &f, size_t count) {
    if (count <= 1 || f.autoflip_ms == 0)
        return 0;
    uint64_t ms = (uint64_t)(ui::now() * 1000.0);
    return (size_t)((ms / f.autoflip_ms) % count);
}

void draw_livearea(ImDrawList *dl, float dt, const GamePtr &g, bool focused, float alpha_) {
    auto &st = state();
    ImVec2 sz = ui::screen();
    library().ensure_livearea(g);
    const LiveArea &la = g->live;
    const LiveLayout &lay = live_layout(la.style);

    // Fit the 960x544 Vita screen between the bars
    float top = ui::S(kTopBar + 24), bottom = sz.y - ui::S(kHintBar + 16);
    float K = (bottom - top) / 544.f;
    float W = 960.f * K;
    ImVec2 O(sz.x / 2 - W / 2, top);
    auto P = [&](float x, float y) { return ImVec2(O.x + x * K, O.y + y * K); };
    ImU32 white = ui::alpha(IM_COL32_WHITE, alpha_);

    // Card
    dl->AddRectFilled(ImVec2(O.x - ui::S(8), O.y - ui::S(8)), ImVec2(O.x + W + ui::S(8), O.y + 544 * K + ui::S(8)), ui::alpha(IM_COL32(0, 0, 0, 120), alpha_), ui::S(28));

    // Background (840x500 at 60,44)
    ImVec2 bga = P(60, 44), bgb = P(900, 544);
    TexturePtr bg = la.background.empty() ? nullptr : ui::image(la.background, 1024);
    if (bg)
        ui::rounded_image(dl, bg, bga, bgb, ui::S(18), white);
    else {
        // No LiveArea art: use the banner art if we have it, otherwise a soft panel
        std::wstring hero = art::hero(g);
        TexturePtr ht = hero.empty() ? nullptr : ui::image(hero, 1280);
        if (ht)
            ui::cover_image(dl, ht, bga, bgb, ui::S(18), white);
        else
            dl->AddRectFilledMultiColor(bga, bgb, ui::alpha(IM_COL32(60, 74, 130, 255), alpha_), ui::alpha(IM_COL32(90, 70, 150, 255), alpha_), ui::alpha(IM_COL32(30, 36, 70, 255), alpha_), ui::alpha(IM_COL32(26, 30, 60, 255), alpha_));
    }

    // Frames
    for (const auto &f : la.frames) {
        auto it = lay.frames.find(f.id);
        if (it == lay.frames.end())
            continue;
        const auto &fr = it->second;
        dl->PushClipRect(P(fr.x, fr.y), P(fr.x + fr.w, fr.y + fr.h), true);
        if (!f.background.files.empty()) {
            auto tex = ui::image(f.background.files[cycle_index(f, f.background.files.size())]);
            float x, y, w, h;
            place(f.background, tex, fr, x, y, w, h);
            if (tex)
                dl->AddImage(ImTextureRef(tex->id()), P(x, y), P(x + w, y + h), ImVec2(0, 0), ImVec2(1, 1), white);
        }
        if (!f.image.files.empty()) {
            auto tex = ui::image(f.image.files[cycle_index(f, f.image.files.size())]);
            float x, y, w, h;
            place(f.image, tex, fr, x, y, w, h);
            if (tex)
                dl->AddImage(ImTextureRef(tex->id()), P(x, y), P(x + w, y + h), ImVec2(0, 0), ImVec2(1, 1), white);
        }
        if (!f.text.empty()) {
            float ty = fr.y + 8;
            for (const auto &s : f.text) {
                float size = s.size * K / ui::scale();
                ImU32 col = ui::alpha(s.color, alpha_);
                ImVec2 ts = ui::text_size(size, s.text, (fr.w - 16) * K);
                float tx = fr.x + 8;
                if (f.text_align == "center")
                    tx = fr.x + (fr.w - ts.x / K) / 2;
                else if (f.text_align == "right")
                    tx = fr.x + fr.w - 8 - ts.x / K;
                ui::text_shadow(dl, size, P(tx, ty), col, s.text, (fr.w - 16) * K);
                ty += ts.y / K + 4;
            }
        }
        dl->PopClipRect();
    }

    // Action buttons (top), like the Vita's manual/update buttons
    struct Btn {
        const char *label;
        ImU32 color;
    };
    static const Btn btns[] = {{"Info", IM_COL32(47, 127, 216, 255)}, {"Game settings", IM_COL32(229, 138, 31, 255)}, {"Art", IM_COL32(214, 60, 130, 255)}};
    static int focus_row = 0; // 0 gate, 1 buttons
    static int btn_sel = 0;
    float bw = 64, gap = 18;
    float bx0 = 480 - (3 * bw + 2 * gap) / 2;
    for (int i = 0; i < 3; ++i) {
        ImVec2 a = P(bx0 + i * (bw + gap), 54), b = P(bx0 + i * (bw + gap) + bw, 54 + bw);
        bool on = focused && focus_row == 1 && btn_sel == i;
        dl->AddRectFilled(ImVec2(a.x - ui::S(3), a.y - ui::S(3)), ImVec2(b.x + ui::S(3), b.y + ui::S(3)), ui::alpha(IM_COL32(255, 255, 255, 230), alpha_), ui::S(18));
        dl->AddRectFilled(a, b, ui::alpha(btns[i].color, alpha_), ui::S(16));
        ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2);
        float s = (b.x - a.x) * 0.22f;
        ImU32 ic = ui::alpha(IM_COL32_WHITE, alpha_);
        if (i == 0) {
            dl->AddCircle(c, s * 1.2f, ic, 32, ui::S(3));
            dl->AddLine(ImVec2(c.x, c.y - s * 0.1f), ImVec2(c.x, c.y + s * 0.6f), ic, ui::S(4));
            dl->AddCircleFilled(ImVec2(c.x, c.y - s * 0.55f), ui::S(3), ic);
        } else if (i == 1) {
            for (int k = -1; k <= 1; ++k) {
                dl->AddLine(ImVec2(c.x - s * 1.2f, c.y + k * s * 0.7f), ImVec2(c.x + s * 1.2f, c.y + k * s * 0.7f), ic, ui::S(3));
                dl->AddCircleFilled(ImVec2(c.x + k * s * 0.6f, c.y + k * s * 0.7f), ui::S(5), ic);
            }
        } else {
            dl->AddRect(ImVec2(c.x - s * 1.2f, c.y - s), ImVec2(c.x + s * 1.2f, c.y + s), ic, ui::S(3), ui::S(3));
            dl->AddTriangleFilled(ImVec2(c.x - s, c.y + s * 0.8f), ImVec2(c.x - s * 0.2f, c.y - s * 0.1f), ImVec2(c.x + s * 0.4f, c.y + s * 0.8f), ic);
        }
        if (on)
            ui::focus_ring(dl, a, b, ui::S(16), 1.f);
        const auto &ptr = pointer();
        if (focused && ptr.clicked && ptr.x > a.x && ptr.x < b.x && ptr.y > a.y && ptr.y < b.y) {
            focus_row = 1;
            btn_sel = i;
            if (i == 0)
                open_overlay(Overlay::Info, g);
            else if (i == 1)
                open_overlay(Overlay::GameSettings, g);
            else
                open_overlay(Overlay::ArtPicker, g);
        }
    }

    // Gate
    float gx = lay.gate_x, gy = lay.gate_y;
    ImVec2 ga = P(gx, gy), gb = P(gx + 280, gy + 158);
    float &gf = ui::anim("gate" + g->title_id);
    gf = ui::approach(gf, focused && focus_row == 0 ? 1.f : 0.f, 14.f, dt);
    // Launch zoom
    if (st.launching && focused) {
        st.gate_zoom = std::min(1.f, st.gate_zoom + dt * 2.6f);
        if (st.gate_zoom >= 1.f) {
            st.launching = false;
            st.gate_zoom = 0.f;
            launch(g);
        }
    }
    float z = ui::ease_in_out(st.launching && focused ? st.gate_zoom : 0.f);
    ImVec2 za(ga.x + (0 - ga.x) * z, ga.y + (0 - ga.y) * z), zb(gb.x + (sz.x - gb.x) * z, gb.y + (sz.y - gb.y) * z);
    dl->AddRectFilled(ImVec2(za.x - ui::S(6), za.y - ui::S(6)), ImVec2(zb.x + ui::S(6), zb.y + ui::S(6)), ui::alpha(IM_COL32(255, 255, 255, 240), alpha_), ui::S(16) * (1 - z));
    TexturePtr gate = la.gate.empty() ? nullptr : ui::image(la.gate, 512);
    if (gate)
        ui::rounded_image(dl, gate, za, zb, ui::S(12) * (1 - z), white);
    else {
        auto icon = ui::image(g->icon(), 256);
        dl->AddRectFilled(za, zb, ui::alpha(IM_COL32(20, 26, 56, 255), alpha_), ui::S(12) * (1 - z));
        if (icon) {
            float r = (zb.y - za.y) * 0.32f;
            ui::circle_image(dl, icon, ImVec2((za.x + zb.x) / 2, za.y + (zb.y - za.y) * 0.42f), r, white);
        }
    }
    if (z < 0.05f) {
        // "Start" bar
        ImVec2 sa(ga.x + (gb.x - ga.x) * 0.25f, gb.y - 40 * K), sb(gb.x - (gb.x - ga.x) * 0.25f, gb.y - 8 * K);
        dl->AddRectFilled(sa, sb, ui::alpha(IM_COL32(31, 162, 224, 255), alpha_), 10 * K);
        ui::text_centered(dl, 15 * K / ui::scale(), ImVec2((sa.x + sb.x) / 2, (sa.y + sb.y) / 2), white, "Start");
        if (gf > 0.01f) {
            float pulse = 0.5f + 0.5f * (float)std::sin(ui::now() * 3.5);
            dl->AddRect(ImVec2(ga.x - ui::S(12), ga.y - ui::S(12)), ImVec2(gb.x + ui::S(12), gb.y + ui::S(12)), ui::alpha(ui::kCyan, gf * (0.5f + 0.5f * pulse) * alpha_), ui::S(20), ui::S(5));
        }
    }
    if (z > 0.f) {
        // Zoom into the game's picture (never to black): this frame stays on screen while it starts
        TexturePtr pic = bg ? bg : (gate ? gate : ui::image(g->icon(), 256));
        float k = z * z;
        dl->AddRectFilled(za, zb, ui::alpha(IM_COL32(5, 7, 16, 255), k));
        if (pic)
            ui::cover_image(dl, pic, za, zb, 0.f, ui::alpha(IM_COL32_WHITE, k));
        if (z > 0.6f) {
            float t = (z - 0.6f) / 0.4f;
            ImVec2 sz2 = ui::screen();
            dl->AddRectFilledMultiColor(ImVec2(0, sz2.y * 0.7f), sz2, IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0), ui::alpha(IM_COL32(0, 0, 0, 200), t), ui::alpha(IM_COL32(0, 0, 0, 200), t));
            ui::text_shadow(dl, 34, ImVec2(ui::S(80), sz2.y - ui::S(150)), ui::alpha(ui::kText, t), "Starting " + g->title + "...");
        }
    }

    // Title strip
    ImVec2 ta = P(60, 470), tb = P(900, 544);
    dl->AddRectFilledMultiColor(ta, tb, IM_COL32(5, 7, 16, 0), IM_COL32(5, 7, 16, 0), ui::alpha(IM_COL32(5, 7, 16, 220), alpha_), ui::alpha(IM_COL32(5, 7, 16, 220), alpha_));
    std::string title = ui::ellipsize(34, g->title, (tb.x - ta.x) * 0.7f);
    ui::text_shadow(dl, 34, ImVec2(ta.x + ui::S(24), ta.y + ui::S(14)), ui::alpha(ui::kText, alpha_), title);
    std::string sub = g->title_id + (g->app_ver.empty() ? "" : "  v" + g->app_ver) + "   " + fmt_playtime(g->play_seconds);
    ui::text_shadow(dl, 22, ImVec2(ta.x + ui::S(24), ta.y + ui::S(60)), ui::alpha(IM_COL32(220, 226, 250, 255), alpha_), sub);
    const char *lbl = state_label(*g);
    ImU32 pc = g->state == GameState::Ready ? ui::kMint : g->state == GameState::NeedsDecrypt ? ui::kAmber : ui::kPink;
    ImVec2 ps = ui::text_size(22, lbl);
    ui::pill(dl, ImVec2(tb.x - ui::S(24) - ps.x - ui::S(24), ta.y + ui::S(34)), 22, lbl, ui::alpha(pc, alpha_), ui::kDark);

    if (!focused)
        return;

    // Input
    static float hold_b = 0.f;
    if (st.launching)
        return;
    if (pressed(Up) && focus_row == 0) {
        focus_row = 1;
        audio::play_sfx(Sfx::Move);
    } else if (pressed(Down) && focus_row == 1) {
        focus_row = 0;
        audio::play_sfx(Sfx::Move);
    }
    if (focus_row == 1) {
        if (pressed(Left) && btn_sel > 0) {
            btn_sel--;
            audio::play_sfx(Sfx::Move);
        }
        if (pressed(Right) && btn_sel < 2) {
            btn_sel++;
            audio::play_sfx(Sfx::Move);
        }
    }
    if (pressed(A)) {
        if (focus_row == 0) {
            st.launching = true;
            st.gate_zoom = 0.f;
            audio::play_sfx(Sfx::Open);
        } else if (btn_sel == 0)
            open_overlay(Overlay::Info, g);
        else if (btn_sel == 1)
            open_overlay(Overlay::GameSettings, g);
        else
            open_overlay(Overlay::ArtPicker, g);
    }
    if (pointer().clicked && pointer().x > ga.x && pointer().x < gb.x && pointer().y > ga.y && pointer().y < gb.y) {
        st.launching = true;
        st.gate_zoom = 0.f;
        audio::play_sfx(Sfx::Open);
    }
    if (pressed(Y))
        open_overlay(Overlay::Info, g);
    if (pressed(X))
        open_overlay(Overlay::GameSettings, g);
    if (held(B)) {
        hold_b += dt;
        if (hold_b > 0.6f) {
            // Peel the LiveArea away (close it)
            hold_b = 0.f;
            auto &ol = st.open_live;
            ol.erase(std::remove(ol.begin(), ol.end(), g), ol.end());
            st.view = std::min(st.view, (int)ol.size());
            if (st.view == 0)
                st.page = Page::Home;
            audio::play_sfx(Sfx::Back);
            toast("Closed " + g->short_title);
            consume();
            return;
        }
    } else if (released(B) && hold_b > 0.f) {
        hold_b = 0.f;
        st.view = 0;
        st.page = Page::Home;
        audio::play_sfx(Sfx::Back);
    }
    if (hold_b > 0.1f) {
        float p = std::min(1.f, hold_b / 0.6f);
        ImVec2 c(gb.x + ui::S(40), ga.y);
        dl->PathArcTo(c, ui::S(18), -1.5708f, -1.5708f + 6.2832f * p, 32);
        dl->PathStroke(ui::kPink, ui::S(5));
    }
    draw_hints(dl, {{"A", focus_row == 0 ? "Start" : "Select"}, {"Y", "Info"}, {"X", "Game settings"}, {"B", "Home"}, {"Hold B", "Close"}});
}

} // namespace vexel::shell
