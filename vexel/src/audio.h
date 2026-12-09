#pragma once
#include "pch.h"
#include "synth.h"

namespace vexel::audio {

enum class MusicMode { Mix = 0, VitaOnly = 1, VexelOnly = 2, MineOnly = 3 };

bool init();
void shutdown();

void play_sfx(Sfx s);
void set_menu_active(bool active); // false while a game runs (music stops)
void next_track();
void rescan_music();                // after firmware/theme/music folder changes
std::string now_playing();
void apply_settings();              // volumes, mode

} // namespace vexel::audio
