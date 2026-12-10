#include "emu.h"
#include "art.h"
#include "audio.h"
#include "fsutil.h"
#include "gpu.h"
#include "input.h"
#include "settings.h"

#ifdef VEXEL_WITH_CORE
#include <vexel_core.h>
#endif

namespace vexel::emu {

static std::atomic<int> g_core_state{0}; // 0 not started, 1 starting, 2 ready, 3 failed
static std::string g_core_error;
static std::atomic<int> g_fw_progress{-1};
static std::mutex g_mutex;

#ifdef VEXEL_WITH_CORE
static std::thread g_worker;
#endif

static bool g_safe_mode = false;
void set_safe_mode(bool on) { g_safe_mode = on; }

void start_core() {
#ifdef VEXEL_WITH_CORE
    if (g_safe_mode) {
        log("Core init skipped (safe mode)");
        return;
    }
    int expected = 0;
    if (!g_core_state.compare_exchange_strong(expected, 1))
        return;
    g_worker = std::thread([] {
        log("Core init: starting (data %s)", narrow(paths().data).c_str());
        vexel_core::InitInfo info;
        info.root = std::filesystem::path(paths().data);
        info.static_assets = std::filesystem::path(fsx::install_dir());
        std::string err;
        bool ok = false;
        try {
            ok = vexel_core::init(info, err);
        } catch (const std::exception &e) {
            err = e.what();
        } catch (...) {
            err = "unknown error";
        }
        {
            std::lock_guard<std::mutex> l(g_mutex);
            g_core_error = err;
        }
        g_core_state = ok ? 2 : 3;
        log("Core init: %s %s", ok ? "ready" : "failed", err.c_str());
    });
    g_worker.detach();
#endif
}

bool core_linked() {
#ifdef VEXEL_WITH_CORE
    return true;
#else
    return false;
#endif
}

bool core_ready() { return g_core_state == 2; }

// Games run through Vita3K's Vulkan renderer on Mesa Dozen when the core is linked.
bool core_available() { return core_linked() && core_ready(); }

#ifdef VEXEL_WITH_CORE
static GamePtr g_playing;
static double g_play_start = 0;
static float g_exit_hold = 0.f;

static double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
#endif

std::string core_status() {
    if (!core_linked())
        return "The emulation core is not in this build yet. Vexel's D3D12 core is being ported; games will boot once it lands.";
    if (g_core_state == 3) {
        std::lock_guard<std::mutex> l(g_mutex);
        return "The emulation core didn't start: " + g_core_error;
    }
    if (g_core_state != 2)
        return "The emulation core is starting...";
    return "The core is running (firmware and installs work). Games start once the D3D12 renderer lands.";
}

bool boot(const GamePtr &g, std::string &error) {
    if (!g) {
        error = "No game selected.";
        return false;
    }
    if (g->state == GameState::NeedsDecrypt) {
        error = core_ready() ? "This dump is still being decrypted. Give it a moment." : "This dump is still encrypted. Vexel decrypts it as soon as the core is ready.";
        return false;
    }
#ifdef VEXEL_WITH_CORE
    if (!core_ready()) {
        error = core_status();
        return false;
    }
    if (!firmware_installed())
        log("Boot %s without firmware installed (many games need it)", g->title_id.c_str());
    // The core runs games from its own ux0:app. Games found elsewhere get installed there first.
    bool known = false;
    for (auto &a : vexel_core::apps())
        if (a.title_id == g->title_id || a.path == g->title_id)
            known = true;
    if (!known) {
        install_game(g, nullptr);
        error = "Vexel is adding this game to its library first. Press Start again in a moment.";
        log("Boot %s: not in the core's app list yet, installing from %s", g->title_id.c_str(), narrow(g->path).c_str());
        return false;
    }

    // Per-game settings win over global ones
    Settings gs;
    gs.load(fsx::join(paths().games_cfg, widen(g->title_id + ".cfg")));
    auto geti = [&](const char *k, int def) { return gs.has(k) ? gs.get_int(k, def) : settings().get_int(k, def); };
    auto getb = [&](const char *k, bool def) { return gs.has(k) ? gs.get_bool(k, def) : settings().get_bool(k, def); };
    vexel_core::BootOptions opt;
    opt.title_id = g->title_id;
    opt.resolution = (float)(1 + std::clamp(geti("emu.resolution", 0), 0, 3));
    static const char *filters[] = {"Bilinear", "Nearest", "FSR", "FSR"};
    opt.filter = filters[std::clamp(geti("emu.upscaler", 2), 0, 3)];
    auto getf = [&](const char *k, float def) { return gs.has(k) ? gs.get_float(k, def) : settings().get_float(k, def); };
    opt.fsr_sharpness = geti("emu.upscaler", 2) == 3 ? 1.f : getf("emu.fsr_sharpness", 0.5f);
    opt.vsync = getb("emu.vsync", true);
    opt.frame_generation = getb("emu.framegen", true);
    // Never a black screen: show the best picture we have until the game draws
    {
        library().ensure_livearea(g);
        std::vector<std::wstring> candidates = {
            art::hero(g),
            g->live.background,
            fsx::join(g->path, L"sce_sys\\pic0.png"),
            g->live.gate,
            g->icon(),
            fsx::join(fsx::install_dir(), L"Assets\\SplashScreen.png"),
        };
        for (auto &c : candidates) {
            std::vector<uint8_t> bytes;
            if (c.empty() || !fsx::read_file(c, bytes) || bytes.size() < 64)
                continue;
            std::wstring local = fsx::join(fsx::local_dir(), L"vexel_splash.img");
            if (fsx::write_file(local, bytes.data(), bytes.size())) {
                opt.splash = narrow(local);
                log("Launch picture: %s", narrow(c).c_str());
                break;
            }
        }
    }
    opt.width = (int)gpu().width();
    opt.height = (int)gpu().height();

    log("Boot %s (%s): resolution x%.0f, filter %s, vsync %d, frame generation %d", g->title_id.c_str(), g->title.c_str(), opt.resolution, opt.filter.c_str(), opt.vsync ? 1 : 0, opt.frame_generation ? 1 : 0);
    audio::set_menu_active(false);
    gpu().release_swapchain();
    Sleep(120); // let DXGI let go of the window before Dozen makes its swapchain on it
    bool ok = vexel_core::boot(opt, error);
    if (!ok && error.find("Vulkan renderer") != std::string::npos) {
        log("Boot %s: renderer didn't start (%s), retrying once", g->title_id.c_str(), error.c_str());
        Sleep(600);
        error.clear();
        ok = vexel_core::boot(opt, error);
    }
    if (!ok) {
        log("Boot %s failed: %s", g->title_id.c_str(), error.c_str());
        gpu().restore_swapchain();
        audio::set_menu_active(true);
        return false;
    }
    g_playing = g;
    g_play_start = now_s();
    g_exit_hold = 0.f;
    return true;
#else
    error = core_status();
    log("Boot %s (%s) from %s: not started: %s", g->title_id.c_str(), g->title.c_str(), narrow(g->path).c_str(), error.c_str());
    return false;
#endif
}

bool running() {
#ifdef VEXEL_WITH_CORE
    return vexel_core::running();
#else
    return false;
#endif
}

void pause(bool p) {
#ifdef VEXEL_WITH_CORE
    vexel_core::pause(p);
#else
    (void)p;
#endif
}

void stop() {
#ifdef VEXEL_WITH_CORE
    if (!vexel_core::running())
        return;
    vexel_core::stop();
    if (g_playing) {
        uint64_t secs = (uint64_t)std::max(0.0, now_s() - g_play_start);
        library().record_play(g_playing, secs);
        log("Stopped %s after %llu s", g_playing->title_id.c_str(), (unsigned long long)secs);
    }
    g_playing.reset();
    gpu().restore_swapchain();
    audio::set_menu_active(true);
#endif
}

// While a game runs the app only forwards the pad and watches for the exit combo.
// Hold View + Menu for a second to go back to Vexel.
bool game_tick(float dt) {
#ifdef VEXEL_WITH_CORE
    if (!vexel_core::running())
        return false;
    using namespace input;
    PadState p = pad_state(0);
    auto on = [&](Btn b) { return (p.buttons & (1u << b)) != 0; };
    uint32_t b = 0;
    if (on(View)) b |= 0x0001;      // SELECT
    if (on(LS)) b |= 0x0002;        // L3
    if (on(RS)) b |= 0x0004;        // R3
    if (on(Menu)) b |= 0x0008;      // START
    if (on(Up)) b |= 0x0010;
    if (on(Right)) b |= 0x0020;
    if (on(Down)) b |= 0x0040;
    if (on(Left)) b |= 0x0080;
    if (p.lt > 0.5f) b |= 0x0100;   // L2
    if (p.rt > 0.5f) b |= 0x0200;   // R2
    if (on(LB)) b |= 0x0400;        // L1
    if (on(RB)) b |= 0x0800;        // R1
    if (on(Y)) b |= 0x1000;         // TRIANGLE
    if (on(B)) b |= 0x2000;         // CIRCLE
    if (on(A)) b |= 0x4000;         // CROSS
    if (on(X)) b |= 0x8000;         // SQUARE
    vexel_core::set_pad(b, p.lx, -p.ly, p.rx, -p.ry);

    g_exit_hold = (on(View) && on(Menu)) ? g_exit_hold + dt : 0.f;
    if (g_exit_hold > 1.0f || vexel_core::stop_requested()) {
        stop();
        return false;
    }
    return true;
#else
    (void)dt;
    return false;
#endif
}

bool save_state(int) { return false; }
bool load_state(int) { return false; }
bool screenshot(std::wstring &) { return false; }
Stats stats() {
    Stats s;
#ifdef VEXEL_WITH_CORE
    auto c = vexel_core::stats();
    s.fps = (float)c.fps;
    s.frame_ms = (float)c.ms_per_frame;
#endif
    return s;
}

bool firmware_installed() {
    return fsx::exists(fsx::join(paths().vita, L"vs0\\vsh\\etc\\version.txt")) || fsx::is_dir(fsx::join(paths().vita, L"vs0\\data\\internal"));
}

std::string firmware_version() {
    std::string v = settings().get("firmware.version");
    if (v.empty()) {
        v = fsx::read_text(fsx::join(paths().vita, L"vs0\\vsh\\etc\\version.txt"));
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r'))
            v.pop_back();
    }
    return v.empty() ? (firmware_installed() ? "Installed" : "") : v;
}

std::vector<std::wstring> pending_firmware_files() {
    std::vector<std::wstring> out;
    for (auto &e : fsx::list_dir(paths().firmware_drop))
        if (!e.is_dir && fsx::extension_lower(e.name) == L".pup")
            out.push_back(fsx::join(paths().firmware_drop, e.name));
    return out;
}

int firmware_progress() { return g_fw_progress; }

// Installs any PUP waiting in the firmware folder, right away (main firmware first, then fonts).
bool install_pending_firmware(std::function<void(const std::string &)> done) {
#ifdef VEXEL_WITH_CORE
    if (!core_ready() || g_fw_progress >= 0)
        return false;
    auto files = pending_firmware_files();
    if (files.empty())
        return false;
    std::sort(files.begin(), files.end(), [](const std::wstring &a, const std::wstring &b) {
        bool fa = fsx::lower(fsx::filename(a)).find(L"psp2updat") != std::wstring::npos;
        bool fb = fsx::lower(fsx::filename(b)).find(L"psp2updat") != std::wstring::npos;
        return fa < fb;
    });
    g_fw_progress = 0;
    std::thread([files, done] {
        std::string last;
        for (size_t i = 0; i < files.size(); ++i) {
            std::string v;
            try {
                v = vexel_core::install_firmware(std::filesystem::path(files[i]), [i, n = files.size()](uint32_t p) {
                    g_fw_progress = (int)((i * 100 + p) / n);
                });
            } catch (...) {
            }
            log("Firmware %s: %s", narrow(files[i]).c_str(), v.empty() ? "install failed" : ("installed " + v).c_str());
            if (!v.empty()) {
                last = v;
                if (fsx::lower(fsx::filename(files[i])).find(L"psvupdat") != std::wstring::npos)
                    settings().set("firmware.version", v);
            }
            // Keep the file, but out of the drop folder so it isn't installed again
            std::wstring done_dir = fsx::join(paths().firmware_drop, L"installed");
            fsx::make_dirs(done_dir);
            fsx::rename_path(files[i], fsx::join(done_dir, fsx::filename(files[i])));
        }
        settings().save();
        g_fw_progress = -1;
        if (done)
            done(last);
    }).detach();
    return true;
#else
    (void)done;
    return false;
#endif
}

// Decrypts/installs a game the core can handle (NoNpDrm dumps, PKGs with a license).
bool install_game(const GamePtr &g, std::function<void(bool ok, const std::string &title_id)> done) {
#ifdef VEXEL_WITH_CORE
    if (!core_ready() || !g)
        return false;
    std::wstring src = g->path.empty() ? g->source : g->path;
    std::thread([src, done] {
        bool ok = false;
        std::string id;
        try {
            if (fsx::extension_lower(src) == L".vpk" || fsx::extension_lower(src) == L".zip") {
                auto res = vexel_core::install_archive(std::filesystem::path(src), nullptr);
                for (auto &r : res)
                    if (r.ok) {
                        ok = true;
                        id = r.title_id;
                    }
            } else {
                auto r = vexel_core::install_folder(std::filesystem::path(src));
                ok = r.ok;
                id = r.title_id;
            }
        } catch (...) {
        }
        log("Install/decrypt %s: %s %s", narrow(src).c_str(), ok ? "ok" : "failed", id.c_str());
        if (done)
            done(ok, id);
    }).detach();
    return true;
#else
    (void)g;
    (void)done;
    return false;
#endif
}

} // namespace vexel::emu
