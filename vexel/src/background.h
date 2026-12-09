#pragma once
#include "pch.h"

#include <imgui.h>

namespace vexel::background {

struct Palette {
    const char *name;
    ImU32 top, bottom;      // sky gradient
    ImU32 wave[3];          // wave layers back to front
    ImU32 glow_a, glow_b;   // light blobs
};

const std::vector<Palette> &palettes();
void draw(ImDrawList *dl, float dt, float intensity = 1.f); // full screen
void set_accent_shift(float x); // parallax with selection (0..1)

} // namespace vexel::background
