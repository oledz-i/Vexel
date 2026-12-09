// Vexel (Xbox) bridge to the Vita3K core.
#include "vexel_core.h"

#include "archive.h"

#include <app/functions.h>
#include <app/state.h>
#include <config/functions.h>
#include <config/state.h>
#include <emuenv/state.h>
#include <io/state.h>
#include <modules/module_parent.h>
#include <packages/functions.h>
#include <packages/license.h>
#include <packages/pkg.h>
#include <packages/sfo.h>
#include <util/exit_code.h>
#include <util/fs.h>
#include <util/log.h>

#include <memory>
#include <mutex>

namespace vexel_core {

namespace {
std::mutex g_mutex;
std::unique_ptr<EmuEnvState> g_emuenv;
Config g_cfg{};
Root g_root;
bool g_ready = false;
} // namespace

bool init(const InitInfo &info, std::string &error) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_ready)
        return true;

    const fs::path root = info.root;
    g_root.set_static_assets_path(info.static_assets);
    g_root.set_vita_fs_path(root / "vita");
    g_root.set_config_path(root / "config" / "core");
    g_root.set_log_path(root / "logs");
    g_root.set_shared_path(root);
    g_root.set_cache_path(root / "cache" / "core");
    g_root.set_patch_path(root / "patch");
    g_root.set_cheat_path(root / "cheats");
    for (const auto &p : { g_root.get_vita_fs_path(), g_root.get_config_path(), g_root.get_log_path(), g_root.get_cache_path(), g_root.get_patch_path(), g_root.get_cheat_path() })
        fs::create_directories(p);

    if (logging::init(g_root, false) != Success) {
        error = "Could not start the core log";
        return false;
    }

    char arg0[] = "Vexel";
    char *argv[] = { arg0, nullptr };
    if (config::init_config(g_cfg, 1, argv, g_root, false) != Success) {
        error = "Could not load the core config";
        return false;
    }

    g_emuenv = std::make_unique<EmuEnvState>();
    if (!app::init(*g_emuenv, g_cfg, g_root)) {
        error = "The emulated environment did not start";
        g_emuenv.reset();
        return false;
    }
    init_libraries(*g_emuenv);
    if (!app::init_apps_list(*g_emuenv))
        LOG_WARN("Vexel: apps list is empty or unreadable");
    app::load_users(*g_emuenv);
    g_ready = true;
    LOG_INFO("Vexel core ready");
    return true;
}

bool initialized() {
    return g_ready;
}

std::string install_firmware(const fs::path &pup, const std::function<void(uint32_t)> &progress) {
    fs::create_directories(g_root.get_vita_fs_path());
    return install_pup(g_root.get_vita_fs_path(), pup, progress);
}

bool firmware_installed() {
    return fs::exists(g_root.get_vita_fs_path() / "vs0" / "vsh" / "etc" / "version.txt")
        || fs::exists(g_root.get_vita_fs_path() / "vs0" / "data" / "internal");
}

std::vector<Installed> install_archive(const fs::path &archive, const std::function<void(float)> &progress) {
    std::vector<Installed> out;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready)
        return out;
    const auto contents = ::install_archive(*g_emuenv, archive, [&](ArchiveContents c) {
        if (progress && c.progress.has_value())
            progress(*c.progress);
    });
    for (const auto &c : contents) {
        Installed i;
        i.title_id = c.title_id;
        i.title = c.title;
        i.category = c.category;
        i.ok = c.state;
        out.push_back(i);
    }
    app::init_apps_list(*g_emuenv);
    return out;
}

Installed install_folder(const fs::path &folder) {
    Installed i;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready) {
        i.error = "Core not ready";
        return i;
    }
    const uint32_t n = install_contents(*g_emuenv, folder);
    i.ok = n > 0;
    i.title_id = g_emuenv->app_info.app_title_id;
    i.title = g_emuenv->app_info.app_title;
    i.category = g_emuenv->app_info.app_category;
    if (!i.ok)
        i.error = "Nothing could be installed from this folder";
    app::init_apps_list(*g_emuenv);
    return i;
}

Installed install_pkg(const fs::path &pkg, const std::string &zrif, const std::function<void(float)> &progress) {
    Installed i;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready) {
        i.error = "Core not ready";
        return i;
    }
    std::string z = zrif;
    i.ok = ::install_pkg(pkg, *g_emuenv, z, progress);
    i.title_id = g_emuenv->app_info.app_title_id;
    i.title = g_emuenv->app_info.app_title;
    i.category = g_emuenv->app_info.app_category;
    app::init_apps_list(*g_emuenv);
    return i;
}

bool install_license(const fs::path &rif) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_ready && copy_license(*g_emuenv, rif);
}

std::vector<AppEntry> apps() {
    std::vector<AppEntry> out;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready)
        return out;
    auto &state = g_emuenv->app.apps_list;
    std::lock_guard<std::mutex> apps_lock(state.mutex);
    for (const auto &a : state.apps)
        out.push_back({ a.title_id, a.title, a.path });
    return out;
}

bool refresh_apps() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_ready && app::init_apps_list(*g_emuenv);
}

} // namespace vexel_core
