#pragma once
#include "pch.h"
#include "gpu.h"

#include <imgui.h>

namespace vexel::ui {

// Colors (ABGR via IM_COL32)
constexpr ImU32 kInk = IM_COL32(7, 9, 18, 255);
constexpr ImU32 kPanel = IM_COL32(16, 21, 44, 240);
constexpr ImU32 kPanel2 = IM_COL32(26, 33, 66, 255);
constexpr ImU32 kText = IM_COL32(238, 242, 255, 255);
constexpr ImU32 kMuted = IM_COL32(154, 163, 199, 255);
constexpr ImU32 kCyan = IM_COL32(94, 200, 255, 255);
constexpr ImU32 kViolet = IM_COL32(167, 139, 250, 255);
constexpr ImU32 kMint = IM_COL32(124, 245, 198, 255);
constexpr ImU32 kPink = IM_COL32(255, 122, 182, 255);
constexpr ImU32 kAmber = IM_COL32(255, 196, 107, 255);
constexpr ImU32 kDark = IM_COL32(7, 16, 31, 255);

inline ImU32 alpha(ImU32 c, float a) {
    int al = (int)(((c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(a, 0.f, 1.f));
    return (c & ~IM_COL32_A_MASK) | ((ImU32)al << IM_COL32_A_SHIFT);
}

struct Fonts {
    ImFont *body = nullptr;  // Roboto
    ImFont *title = nullptr; // Roboto (same file, used at bigger sizes)
};
Fonts &fonts();

bool init(float ui_scale);
void shutdown();
void new_frame(float dt, uint32_t width, uint32_t height);
void render(ID3D12GraphicsCommandList *list);

// Layout: everything is designed for 1920x1080 and scaled to the output.
float S(float v);           // design px -> output px
ImVec2 S(float x, float y);
float scale();
ImVec2 screen();            // output size

// Text
ImVec2 text_size(float size, const std::string &s, float wrap = 0.f);
void text(ImDrawList *dl, float size, ImVec2 pos, ImU32 col, const std::string &s, float wrap = 0.f);
void text_shadow(ImDrawList *dl, float size, ImVec2 pos, ImU32 col, const std::string &s, float wrap = 0.f);
void text_centered(ImDrawList *dl, float size, ImVec2 center, ImU32 col, const std::string &s);
std::string ellipsize(float size, const std::string &s, float max_w);

// Images: async cache keyed by path (+ size). Returns null until loaded.
TexturePtr image(const std::wstring &path, int max_dim = 0);
TexturePtr image_from_memory(const std::string &key, const std::vector<uint8_t> &bytes, int max_dim = 0);
void drop_image(const std::wstring &path);
void image_cache_trim();

// Animation helpers
float approach(float cur, float target, float speed, float dt);
float ease_out(float t);
float ease_in_out(float t);
double now();

// Drawing helpers
void rounded_image(ImDrawList *dl, const TexturePtr &tex, ImVec2 a, ImVec2 b, float rounding, ImU32 tint = IM_COL32_WHITE);
void circle_image(ImDrawList *dl, const TexturePtr &tex, ImVec2 center, float radius, ImU32 tint = IM_COL32_WHITE);
void cover_image(ImDrawList *dl, const TexturePtr &tex, ImVec2 a, ImVec2 b, float rounding, ImU32 tint = IM_COL32_WHITE);
void focus_ring(ImDrawList *dl, ImVec2 a, ImVec2 b, float rounding, float t);
void pill(ImDrawList *dl, ImVec2 pos, float size, const std::string &s, ImU32 bg, ImU32 fg);
void button_hint(ImDrawList *dl, ImVec2 &pos, const char *button, ImU32 button_color, const std::string &label);

// Simple per-id animated float store
float &anim(const std::string &id, float init = 0.f);

} // namespace vexel::ui
