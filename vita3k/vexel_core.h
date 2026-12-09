// Vexel (Xbox) bridge to the Vita3K core.
// The Vexel app talks to the emulator only through this header.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace vexel_core {

struct InitInfo {
    std::filesystem::path root; // Vexel data folder (vita fs, config, cache, logs live under it)
    std::filesystem::path static_assets; // read-only app folder (shaders, data)
};

// Sets up config, the emulated environment and the installed apps list.
bool init(const InitInfo &info, std::string &error);
bool initialized();

// Firmware (PSVUPDAT.PUP / PSP2UPDAT.PUP). Returns the firmware version, or empty on failure.
std::string install_firmware(const std::filesystem::path &pup, const std::function<void(uint32_t percent)> &progress);
bool firmware_installed();

struct Installed {
    std::string title_id;
    std::string title;
    std::string category;
    bool ok = false;
    std::string error;
};

// Install a .vpk/.zip, an extracted (or NoNpDrm-encrypted) game folder, or a .pkg with its zRIF.
// Encrypted dumps are decrypted here, once, so games are ready before they're launched.
std::vector<Installed> install_archive(const std::filesystem::path &archive, const std::function<void(float)> &progress);
Installed install_folder(const std::filesystem::path &folder);
Installed install_pkg(const std::filesystem::path &pkg, const std::string &zrif, const std::function<void(float)> &progress);
bool install_license(const std::filesystem::path &rif_or_work_bin);

// Apps the core knows about (ux0:app)
struct AppEntry {
    std::string title_id;
    std::string title;
    std::string path; // app path as the core names it (usually the title id)
};
std::vector<AppEntry> apps();
bool refresh_apps();

// ---- Playing a game ----
// Graphics come from Vita3K's Vulkan renderer running on Mesa's Dozen (Vulkan on D3D12),
// which presents straight to the app's CoreWindow. The app must release its own
// swapchain before boot() and recreate it after the game stops.
struct BootOptions {
    std::string title_id; // app path (usually the title id)
    float resolution = 1.0f; // internal resolution multiplier
    std::string filter = "FSR"; // "FSR", "Bilinear", "Nearest"
    bool vsync = true;
    std::string splash; // picture shown until the game draws (UTF-8 path); falls back to pic0/icon0
    float fsr_sharpness = 0.5f; // 0..1, 1 = sharpest
    bool frame_generation = true; // generated in-between frames when the game runs at 30 or below
    int width = 1920; // output size (Dozen renders the swapchain at the console's render size)
    int height = 1080;
};
bool boot(const BootOptions &options, std::string &error);
bool running(); // a game session is active
bool stop_requested(); // the game asked to quit / crashed
void stop();
void pause(bool paused);
bool paused();

// Pad input from the app (merged with SDL gamepads). Buttons are SCE_CTRL_* bits.
void set_pad(uint32_t buttons, float lx, float ly, float rx, float ry);

struct Stats {
    uint32_t fps = 0;
    uint32_t ms_per_frame = 0;
    uint64_t ram_mb = 0;
};
Stats stats();
std::string log_path();

} // namespace vexel_core
