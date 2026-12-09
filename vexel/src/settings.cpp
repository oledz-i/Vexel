#include "settings.h"
#include "fsutil.h"

#include <sstream>

namespace vexel {

void Settings::load(const std::wstring &path) {
    std::lock_guard<std::mutex> lock(mutex_);
    path_ = path;
    values_.clear();
    std::istringstream in(fsx::read_text(path));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        values_[line.substr(0, eq)] = line.substr(eq + 1);
    }
}

bool Settings::save() const {
    std::string out = "# Vexel settings\n";
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &[k, v] : values_)
            out += k + "=" + v + "\n";
    }
    return fsx::write_text(path_, out);
}

std::string Settings::get(const std::string &key, const std::string &def) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = values_.find(key);
    return it == values_.end() ? def : it->second;
}

int Settings::get_int(const std::string &key, int def) const {
    std::string v = get(key);
    if (v.empty())
        return def;
    try {
        return std::stoi(v);
    } catch (...) {
        return def;
    }
}

float Settings::get_float(const std::string &key, float def) const {
    std::string v = get(key);
    if (v.empty())
        return def;
    try {
        return std::stof(v);
    } catch (...) {
        return def;
    }
}

bool Settings::get_bool(const std::string &key, bool def) const {
    std::string v = get(key);
    if (v.empty())
        return def;
    return v == "1" || v == "true" || v == "on";
}

void Settings::set(const std::string &key, const std::string &value) {
    std::lock_guard<std::mutex> lock(mutex_);
    values_[key] = value;
}

void Settings::set_float(const std::string &key, float v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.3f", v);
    set(key, buf);
}

void Settings::erase(const std::string &key) {
    std::lock_guard<std::mutex> lock(mutex_);
    values_.erase(key);
}

std::vector<std::string> Settings::get_list(const std::string &key) const {
    std::vector<std::string> out;
    std::string v = get(key);
    size_t start = 0;
    while (start <= v.size() && !v.empty()) {
        size_t bar = v.find('|', start);
        std::string item = v.substr(start, bar == std::string::npos ? std::string::npos : bar - start);
        if (!item.empty())
            out.push_back(item);
        if (bar == std::string::npos)
            break;
        start = bar + 1;
    }
    return out;
}

void Settings::set_list(const std::string &key, const std::vector<std::string> &items) {
    std::string v;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i)
            v += "|";
        v += items[i];
    }
    set(key, v);
}

static Paths g_paths;
static Settings g_settings;

Paths &paths() { return g_paths; }
Settings &settings() { return g_settings; }

static void fill_paths(const std::wstring &root) {
    Paths &p = g_paths;
    p.data = root;
    p.config = fsx::join(root, L"config");
    p.games_cfg = fsx::join(p.config, L"games");
    p.vita = fsx::join(root, L"vita");
    p.firmware_drop = fsx::join(root, L"firmware");
    p.music = fsx::join(root, L"music");
    p.themes_drop = fsx::join(root, L"themes");
    p.screenshots = fsx::join(root, L"screenshots");
    p.art_cache = fsx::join(root, L"cache\\art");
    p.meta_cache = fsx::join(root, L"cache\\meta");
    for (auto *d : {&p.config, &p.games_cfg, &p.vita, &p.firmware_drop, &p.music, &p.themes_drop, &p.screenshots, &p.art_cache, &p.meta_cache})
        fsx::make_dirs(*d);
    fsx::make_dirs(fsx::join(p.vita, L"ux0\\app"));
    fsx::make_dirs(fsx::join(p.vita, L"ux0\\theme"));
    fsx::make_dirs(fsx::join(p.vita, L"vs0"));
    fsx::write_text(fsx::join(p.music, L"Put your music here (mp3, wav, wma, m4a, flac).txt"), "Vexel plays these in the menus alongside its own tracks.\n");
    fsx::write_text(fsx::join(p.firmware_drop, L"Put PSVUPDAT.PUP and PSP2UPDAT.PUP here.txt"), "Vexel installs firmware files from this folder automatically.\n");
}

// The data root is remembered in LocalState so it survives switching drives.
void init_paths_and_settings() {
    std::wstring pointer = fsx::join(fsx::local_dir(), L"data_root.txt");
    std::wstring root = widen(fsx::read_text(pointer));
    while (!root.empty() && (root.back() == L'\n' || root.back() == L'\r'))
        root.pop_back();
    if (root.empty() || !fsx::make_dirs(root)) {
        root.clear();
        // Prefer an existing Vexel folder on any drive, then the first USB drive, then internal.
        for (auto &r : fsx::removable_roots()) {
            if (fsx::is_dir(fsx::join(r, L"Vexel"))) {
                root = fsx::join(r, L"Vexel");
                break;
            }
        }
        if (root.empty()) {
            for (auto &r : fsx::removable_roots()) {
                std::wstring cand = fsx::join(r, L"Vexel");
                if (fsx::make_dirs(cand)) {
                    root = cand;
                    break;
                }
            }
        }
        if (root.empty())
            root = fsx::join(fsx::local_dir(), L"Vexel");
        fsx::write_text(pointer, narrow(root));
    }
    fill_paths(root);
    g_settings.load(fsx::join(g_paths.config, L"vexel.cfg"));
    log("Vexel data root: %s", narrow(root).c_str());
}

bool move_data_root(const std::wstring &new_root) {
    if (!fsx::make_dirs(new_root))
        return false;
    fsx::write_text(fsx::join(fsx::local_dir(), L"data_root.txt"), narrow(new_root));
    std::string cfg = fsx::read_text(fsx::join(g_paths.config, L"vexel.cfg"));
    fill_paths(new_root);
    if (!fsx::exists(fsx::join(g_paths.config, L"vexel.cfg")))
        fsx::write_text(fsx::join(g_paths.config, L"vexel.cfg"), cfg);
    g_settings.load(fsx::join(g_paths.config, L"vexel.cfg"));
    return true;
}

} // namespace vexel
