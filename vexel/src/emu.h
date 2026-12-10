#pragma once
#include "pch.h"
#include "library.h"

namespace vexel::emu {

// Bridge to the Vita3K core (D3D12 renderer). The frontend talks only to this.
void set_safe_mode(bool on); // skip the core this run (last launch crashed)
void start_core();   // background init of the core (firmware, installs)
bool core_linked();  // this build contains the core
bool core_ready();   // core initialized
bool core_available(); // games can boot
std::string core_status();

bool boot(const GamePtr &g, std::string &error);
bool running();
bool game_tick(float dt); // call every frame while a game runs; false once it has stopped
void pause(bool p);
void stop();
bool save_state(int slot);
bool load_state(int slot);
bool screenshot(std::wstring &out_path);

struct Stats {
    float fps = 0, frame_ms = 0;
    uint64_t ram_mb = 0;
};
Stats stats();

// Firmware
bool firmware_installed();
std::string firmware_version();
std::vector<std::wstring> pending_firmware_files(); // PUPs waiting in the drop folder
int firmware_progress(); // -1 when idle, else 0..100
bool install_pending_firmware(std::function<void(const std::string &version)> done);
bool install_game(const GamePtr &g, std::function<void(bool ok, const std::string &title_id)> done);

} // namespace vexel::emu
