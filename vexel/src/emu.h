#pragma once
#include "pch.h"
#include "library.h"

namespace vexel::emu {

// Bridge to the Vita3K core (D3D12 renderer). The frontend talks only to this.
bool core_available();
std::string core_status();

bool boot(const GamePtr &g, std::string &error);
bool running();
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

} // namespace vexel::emu
