// Vexel (Xbox) bridge to the Vita3K core.
#include "vexel_core.h"

#include "archive.h"

#include <app/functions.h>
#include <app/session_controller.h>
#include <app/state.h>
#include <config/functions.h>
#include <config/state.h>
#include <ctrl/functions.h>
#include <ctrl/state.h>
#include <emuenv/app_launch_request.h>
#include <emuenv/state.h>
#include <io/state.h>
#include <modules/module_parent.h>
#include <overlay/display_manager.h>
#include <overlay/shader_precompile_progress.h>
#include <packages/functions.h>
#include <packages/license.h>
#include <packages/pkg.h>
#include <packages/sfo.h>
#include <renderer/frame_host.h>
#include <renderer/state.h>
#include <renderer/vulkan/frame_gen.h>
#include <util/exit_code.h>
#include <util/fs.h>
#include <util/log.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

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

// ---------------------------------------------------------------------------
// Game sessions
// ---------------------------------------------------------------------------
namespace {

// The "window" the renderer draws into. Dozen's UWP build presents to the app's
// CoreWindow itself, so the handle only has to be non-null.
class XboxFrameHost final : public renderer::FrameHost {
public:
    renderer::DisplayHandle handle() const override {
        return renderer::Win32DisplayHandle{ reinterpret_cast<void *>(1) };
    }
    int drawable_width() const override { return width; }
    int drawable_height() const override { return height; }
    std::vector<std::string> font_dirs() const override { return {}; }
    int width = 1920;
    int height = 1080;
};

XboxFrameHost g_frame_host;
std::unique_ptr<app::AppSessionController> g_session;
std::thread g_session_thread;
std::atomic<bool> g_running{ false };
std::atomic<bool> g_quit{ false };
std::atomic<bool> g_stop_requested{ false };
std::mutex g_pad_mutex;
uint32_t g_pad_buttons = 0;
float g_pad_axes[4] = {};

} // namespace

bool boot(const BootOptions &options, std::string &error) {
    if (!g_ready) {
        error = "The core isn't ready yet";
        return false;
    }
    if (g_running) {
        error = "A game is already running";
        return false;
    }
    if (g_session_thread.joinable())
        g_session_thread.join();

    EmuEnvState &emuenv = *g_emuenv;
    g_frame_host.width = options.width;
    g_frame_host.height = options.height;
    emuenv.cfg.current_config.backend_renderer = "Vulkan";
    emuenv.cfg.current_config.resolution_multiplier = options.resolution;
    emuenv.cfg.current_config.screen_filter = options.filter;
    emuenv.cfg.current_config.v_sync = options.vsync;
    renderer::vulkan::vexel_frame_generation = options.frame_generation;
    renderer::vulkan::vexel_fsr_sharpening = (1.f - std::clamp(options.fsr_sharpness, 0.f, 1.f)) * 0.4f;
    app::vexel_launch_splash = options.splash;

    LOG_INFO("Vexel: booting {} (resolution x{}, filter {}, vsync {}, frame generation {})", options.title_id, options.resolution, options.filter, options.vsync, options.frame_generation);

    if (!SDL_Init(SDL_INIT_AUDIO | SDL_INIT_GAMEPAD))
        LOG_WARN("Vexel: SDL_Init(audio, gamepad) failed: {}", SDL_GetError());
    refresh_controllers(emuenv.ctrl, emuenv);

    g_session = std::make_unique<app::AppSessionController>(emuenv);
    AppLaunchRequest request{ .app_path = options.title_id };
    if (!g_session->begin_launch(request, true)) {
        error = "Vita3K can't find this game in its app list (" + options.title_id + ")";
        LOG_ERROR("Vexel: {}", error);
        g_session.reset();
        return false;
    }
    if (!g_session->initialize_renderer(g_frame_host)) {
        error = "The Vulkan renderer (Dozen) didn't start. Check vita3k.log.";
        LOG_ERROR("Vexel: {}", error);
        g_session->stop(app::AppSessionStopReason::LaunchFailure);
        g_session.reset();
        return false;
    }
    // Put the launch picture on the new Vulkan swapchain right away, so loading the
    // game's modules (which can take a few seconds) never shows a black screen
    if (emuenv.renderer && emuenv.overlay_manager && !options.splash.empty()) {
        try {
            auto pic = emuenv.overlay_manager->create<overlay::shader_precompile_progress>();
            auto bg = std::make_unique<overlay::image_info>(options.splash);
            if (pic && bg->get_data()) {
                pic->set_background_image(std::move(bg));
                pic->set_background_only();
                for (int i = 0; i < 3; ++i) {
                    emuenv.renderer->render_frame(emuenv.display, emuenv.gxm, emuenv.mem);
                    emuenv.renderer->swap_window();
                }
                LOG_INFO("Vexel: launch picture shown");
            }
        } catch (const std::exception &e) {
            LOG_WARN("Vexel: launch picture failed: {}", e.what());
        }
    }
    if (!g_session->initialize_runtime()) {
        error = "The game's runtime didn't start. Check vita3k.log.";
        LOG_ERROR("Vexel: {}", error);
        g_session->stop(app::AppSessionStopReason::LaunchFailure);
        g_session.reset();
        return false;
    }
    if (!g_session->load_and_run()) {
        error = "The game didn't load (missing firmware modules, or still encrypted?). Check vita3k.log.";
        LOG_ERROR("Vexel: {}", error);
        g_session->stop(app::AppSessionStopReason::LaunchFailure);
        g_session.reset();
        return false;
    }
    LOG_INFO("Vexel: game started: {}", emuenv.current_app_title);

    g_quit = false;
    g_stop_requested = false;
    g_running = true;
    g_session_thread = std::thread([] {
        EmuEnvState &env = *g_emuenv;
        app::LaunchRuntimeMetrics metrics{};
        while (!g_quit) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_GAMEPAD_ADDED || ev.type == SDL_EVENT_GAMEPAD_REMOVED)
                    refresh_controllers(env.ctrl, env);
            }
            {
                std::lock_guard<std::mutex> pad(g_pad_mutex);
                std::lock_guard<std::mutex> lock(env.ctrl.mutex);
                // The app's pad feed is only used when SDL sees no gamepad, so input isn't doubled
                const bool use_app_pad = env.ctrl.controllers_num == 0;
                env.ctrl.keyboard_state.buttons = use_app_pad ? g_pad_buttons : 0;
                env.ctrl.keyboard_state.buttons_ext = use_app_pad ? g_pad_buttons : 0;
                for (int i = 0; i < 4; ++i)
                    env.ctrl.keyboard_state.axes[i] = use_app_pad ? g_pad_axes[i] : 0.f;
            }
            app::update_runtime_metrics(env, metrics);
            if (env.take_app_launch_request() || g_session->stop_requested() || !g_session->is_running()) {
                g_session->reset_stop_request();
                g_stop_requested = true;
                LOG_INFO("Vexel: the game asked to stop (or stopped)");
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    });
    return true;
}

bool running() {
    return g_running;
}

bool stop_requested() {
    return g_stop_requested;
}

void stop() {
    if (!g_running)
        return;
    LOG_INFO("Vexel: stopping game");
    g_quit = true;
    if (g_session_thread.joinable())
        g_session_thread.join();
    if (g_session) {
        g_session->stop(app::AppSessionStopReason::UserRequest);
        g_session.reset();
    }
    g_running = false;
    g_stop_requested = false;
    {
        std::lock_guard<std::mutex> pad(g_pad_mutex);
        g_pad_buttons = 0;
        std::fill_n(g_pad_axes, 4, 0.f);
    }
}

void pause(bool p) {
    if (g_session)
        g_session->set_pause_reason(app::AppSessionPauseReason::User, p);
}

bool paused() {
    return g_session && g_session->is_paused();
}

void set_pad(uint32_t buttons, float lx, float ly, float rx, float ry) {
    std::lock_guard<std::mutex> pad(g_pad_mutex);
    g_pad_buttons = buttons;
    g_pad_axes[0] = lx;
    g_pad_axes[1] = ly;
    g_pad_axes[2] = rx;
    g_pad_axes[3] = ry;
}

Stats stats() {
    Stats s;
    if (!g_running || !g_emuenv || !g_emuenv->renderer)
        return s;
    const auto &po = g_emuenv->renderer->perf_overlay;
    s.fps = po.fps;
    s.ms_per_frame = po.ms_per_frame;
    return s;
}

std::string log_path() {
    return fs_utils::path_to_utf8(g_root.get_log_path());
}

} // namespace vexel_core
