#pragma once
#include "pch.h"

namespace vexel {

// PS Vita custom themes (theme.xml format), installed in ux0:theme or dropped
// into the Vexel themes folder as extracted folders.
struct VitaTheme {
    std::string id;
    std::string title;
    std::string provider;
    std::wstring dir;
    std::wstring bgm;                      // .at9 (or other audio) for the home screen
    std::vector<std::wstring> backgrounds; // home backgrounds (cycled)
    std::wstring preview;
    uint32_t bar_color = 0;                // RGBA, 0 = none
    uint32_t font_color = 0;
};

std::vector<VitaTheme> scan_themes();
const VitaTheme *active_theme(); // from settings "theme.active" (empty = Vexel theme)
void reload_themes();
const std::vector<VitaTheme> &themes();

// Every Vita BGM file we can find (themes + firmware), for the menu music.
std::vector<std::wstring> vita_music_files();

} // namespace vexel
