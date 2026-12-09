#include "emu.h"
#include "fsutil.h"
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

void start_core() {
#ifdef VEXEL_WITH_CORE
    int expected = 0;
    if (!g_core_state.compare_exchange_strong(expected, 1))
        return;
    g_worker = std::thread([] {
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

// Games can't run until the D3D12 GXM renderer is in, even with the core linked.
bool core_available() { return false; }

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
    error = core_status();
    log("Boot %s (%s) from %s: not started: %s", g->title_id.c_str(), g->title.c_str(), narrow(g->path).c_str(), error.c_str());
    return false;
}

bool running() { return false; }
void pause(bool) {}
void stop() {}
bool save_state(int) { return false; }
bool load_state(int) { return false; }
bool screenshot(std::wstring &) { return false; }
Stats stats() { return {}; }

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
