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
    std::filesystem::path root;          // Vexel data folder (vita fs, config, cache, logs live under it)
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

} // namespace vexel_core
