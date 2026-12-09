#include "background.h"
#include "settings.h"
#include "themes.h"
#include "ui.h"

namespace vexel::background {

const std::vector<Palette> &palettes() {
    static const std::vector<Palette> p = {
        {"Aurora", IM_COL32(9, 12, 34, 255), IM_COL32(20, 18, 58, 255), {IM_COL32(48, 64, 150, 90), IM_COL32(94, 200, 255, 70), IM_COL32(167, 139, 250, 85)}, IM_COL32(94, 200, 255, 50), IM_COL32(167, 139, 250, 60)},
        {"Sunset", IM_COL32(28, 12, 38, 255), IM_COL32(70, 24, 60, 255), {IM_COL32(120, 40, 90, 90), IM_COL32(255, 122, 182, 70), IM_COL32(255, 196, 107, 70)}, IM_COL32(255, 122, 182, 55), IM_COL32(255, 196, 107, 45)},
        {"Lagoon", IM_COL32(4, 22, 30, 255), IM_COL32(8, 44, 58, 255), {IM_COL32(20, 90, 110, 90), IM_COL32(124, 245, 198, 60), IM_COL32(94, 200, 255, 70)}, IM_COL32(124, 245, 198, 45), IM_COL32(94, 200, 255, 45)},
        {"Midnight", IM_COL32(4, 5, 10, 255), IM_COL32(12, 14, 26, 255), {IM_COL32(30, 36, 70, 90), IM_COL32(60, 70, 130, 70), IM_COL32(94, 200, 255, 40)}, IM_COL32(94, 120, 255, 30), IM_COL32(167, 139, 250, 30)},
        {"Bloom", IM_COL32(30, 14, 44, 255), IM_COL32(16, 30, 64, 255), {IM_COL32(167, 139, 250, 80), IM_COL32(255, 122, 182, 60), IM_COL32(94, 200, 255, 70)}, IM_COL32(255, 122, 182, 50), IM_COL32(94, 200, 255, 50)},
    };
    return p;
}

static float g_t = 0;
static float g_shift = 0, g_shift_target = 0;
static int g_theme_bg = 0;
static float g_theme_fade = 1.f;
static double g_theme_switch = 0;

void set_accent_shift(float x) { g_shift_target = x; }

static void wave(ImDrawList *dl, ImVec2 sz, float base_y, float amp, float freq, float speed, float phase, ImU32 col) {
    const int segs = 64;
    ImU32 col_bottom = ui::alpha(col, 0.0f);
    dl->PrimReserve(segs * 6, segs * 4);
    for (int i = 0; i < segs; ++i) {
        float x0 = sz.x * i / segs, x1 = sz.x * (i + 1) / segs;
        auto y = [&](float x) {
            float u = x / sz.x;
            return base_y + amp * (std::sin(u * freq + g_t * speed + phase) * 0.7f + std::sin(u * freq * 2.3f - g_t * speed * 0.6f + phase * 1.7f) * 0.3f);
        };
        float y0 = y(x0), y1 = y(x1);
        ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
        ImDrawIdx idx = (ImDrawIdx)dl->_VtxCurrentIdx;
        dl->PrimWriteIdx(idx);
        dl->PrimWriteIdx((ImDrawIdx)(idx + 1));
        dl->PrimWriteIdx((ImDrawIdx)(idx + 2));
        dl->PrimWriteIdx(idx);
        dl->PrimWriteIdx((ImDrawIdx)(idx + 2));
        dl->PrimWriteIdx((ImDrawIdx)(idx + 3));
        dl->PrimWriteVtx(ImVec2(x0, y0), uv, col);
        dl->PrimWriteVtx(ImVec2(x1, y1), uv, col);
        dl->PrimWriteVtx(ImVec2(x1, sz.y), uv, col_bottom);
        dl->PrimWriteVtx(ImVec2(x0, sz.y), uv, col_bottom);
    }
}

static void glow(ImDrawList *dl, ImVec2 c, float r, ImU32 col) {
    // Soft radial blob built from rings
    for (int i = 8; i >= 1; --i) {
        float k = i / 8.f;
        dl->AddCircleFilled(c, r * k, ui::alpha(col, 0.18f * (1.f - k) + 0.02f), 48);
    }
}

void draw(ImDrawList *dl, float dt, float intensity) {
    g_t += dt * (settings().get_bool("ui.motion", true) ? 1.f : 0.f);
    g_shift = ui::approach(g_shift, g_shift_target, 3.f, dt);
    ImVec2 sz = ui::screen();

    // A Vita theme's own wallpaper replaces the animated scene
    const VitaTheme *theme = active_theme();
    if (theme && !theme->backgrounds.empty()) {
        if (ui::now() - g_theme_switch > 20.0 && theme->backgrounds.size() > 1) {
            g_theme_switch = ui::now();
            g_theme_bg = (g_theme_bg + 1) % (int)theme->backgrounds.size();
            g_theme_fade = 0.f;
        }
        g_theme_fade = std::min(1.f, g_theme_fade + dt * 1.5f);
        int cur = g_theme_bg % (int)theme->backgrounds.size();
        int prev = (cur + (int)theme->backgrounds.size() - 1) % (int)theme->backgrounds.size();
        dl->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(0, 0, 0, 255));
        if (g_theme_fade < 1.f)
            ui::cover_image(dl, ui::image(theme->backgrounds[prev], 1920), ImVec2(0, 0), sz, 0.f);
        ui::cover_image(dl, ui::image(theme->backgrounds[cur], 1920), ImVec2(0, 0), sz, 0.f, ui::alpha(IM_COL32_WHITE, g_theme_fade));
        return;
    }

    const auto &pals = palettes();
    const Palette &p = pals[std::clamp(settings().get_int("ui.background", 0), 0, (int)pals.size() - 1)];
    dl->AddRectFilledMultiColor(ImVec2(0, 0), sz, p.top, p.top, p.bottom, p.bottom);

    float px = (g_shift - 0.5f) * ui::S(60);
    glow(dl, ImVec2(sz.x * 0.78f - px, sz.y * 0.22f + std::sin(g_t * 0.2f) * ui::S(30)), ui::S(520), p.glow_b);
    glow(dl, ImVec2(sz.x * 0.18f - px * 0.5f, sz.y * 0.7f + std::cos(g_t * 0.17f) * ui::S(40)), ui::S(460), p.glow_a);

    // Floating bubbles (a nod to the Vita home screen)
    for (int i = 0; i < 18; ++i) {
        float seed = i * 12.9898f;
        float fx = std::fmod(std::fabs(std::sin(seed) * 43758.5453f), 1.f);
        float speed = 0.012f + 0.02f * std::fmod(std::fabs(std::sin(seed * 1.7f) * 9631.3f), 1.f);
        float fy = 1.1f - std::fmod(g_t * speed + fx * 3.1f, 1.25f);
        float r = ui::S(6 + 26 * std::fmod(std::fabs(std::sin(seed * 2.3f) * 7919.f), 1.f));
        ImVec2 c(sz.x * fx - px * (r / ui::S(32)) + std::sin(g_t * 0.5f + seed) * ui::S(20), sz.y * fy);
        dl->AddCircle(c, r, ui::alpha(IM_COL32(255, 255, 255, 255), 0.10f * intensity), 32, ui::S(1.5f));
        dl->AddCircleFilled(c, r, ui::alpha(IM_COL32(255, 255, 255, 255), 0.03f * intensity), 32);
    }

    wave(dl, sz, sz.y * 0.62f, ui::S(60), 5.0f, 0.25f, 0.f + g_shift, p.wave[0]);
    wave(dl, sz, sz.y * 0.72f, ui::S(45), 7.0f, -0.32f, 1.3f + g_shift * 1.5f, p.wave[1]);
    wave(dl, sz, sz.y * 0.82f, ui::S(35), 4.0f, 0.4f, 2.1f + g_shift * 2.f, p.wave[2]);
}

} // namespace vexel::background
