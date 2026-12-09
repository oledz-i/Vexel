#include "emu.h"
#include "fsutil.h"
#include "settings.h"

namespace vexel::emu {

// The Vita3K core and its D3D12 renderer are being ported in vita3k/ (UWP target).
// Until that library is linked into the app, the frontend reports it plainly
// instead of pretending a game started.
bool core_available() { return false; }

std::string core_status() {
    return "The emulation core is not in this build yet. Vexel's D3D12 core is being ported; games will boot once it lands.";
}

bool boot(const GamePtr &g, std::string &error) {
    if (!g) {
        error = "No game selected.";
        return false;
    }
    if (g->state == GameState::NeedsDecrypt) {
        error = "This dump is still encrypted. Vexel decrypts it automatically when the core is in.";
        return false;
    }
    error = core_status();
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
    std::string v = fsx::read_text(fsx::join(paths().vita, L"vs0\\vsh\\etc\\version.txt"));
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r'))
        v.pop_back();
    return v.empty() ? (firmware_installed() ? "Installed" : "") : v;
}

std::vector<std::wstring> pending_firmware_files() {
    std::vector<std::wstring> out;
    for (auto &e : fsx::list_dir(paths().firmware_drop))
        if (!e.is_dir && fsx::extension_lower(e.name) == L".pup")
            out.push_back(fsx::join(paths().firmware_drop, e.name));
    return out;
}

} // namespace vexel::emu
