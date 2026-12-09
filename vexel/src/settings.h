#pragma once
#include "pch.h"

namespace vexel {

// Simple key=value settings store. Global settings live in <data>/config/vexel.cfg,
// per-game overrides in <data>/config/games/<TITLEID>.cfg.
class Settings {
public:
    void load(const std::wstring &path);
    bool save() const;

    std::string get(const std::string &key, const std::string &def = {}) const;
    int get_int(const std::string &key, int def = 0) const;
    float get_float(const std::string &key, float def = 0.f) const;
    bool get_bool(const std::string &key, bool def = false) const;
    void set(const std::string &key, const std::string &value);
    void set_int(const std::string &key, int v) { set(key, std::to_string(v)); }
    void set_float(const std::string &key, float v);
    void set_bool(const std::string &key, bool v) { set(key, v ? "1" : "0"); }
    bool has(const std::string &key) const { return values_.count(key) != 0; }
    void erase(const std::string &key);
    const std::map<std::string, std::string> &all() const { return values_; }

    // List helpers (stored as '|' separated)
    std::vector<std::string> get_list(const std::string &key) const;
    void set_list(const std::string &key, const std::vector<std::string> &items);

private:
    std::wstring path_;
    std::map<std::string, std::string> values_;
    mutable std::mutex mutex_;
};

struct Paths {
    std::wstring data;        // Vexel data root (USB by default when present)
    std::wstring config;      // data\config
    std::wstring games_cfg;   // data\config\games
    std::wstring vita;        // data\vita  (ux0, vs0, ... like Vita3K's pref path)
    std::wstring firmware_drop; // data\firmware (drop PSVUPDAT.PUP here)
    std::wstring music;       // data\music (drop your own music here)
    std::wstring themes_drop; // data\themes (drop Vita themes here)
    std::wstring screenshots; // data\screenshots
    std::wstring art_cache;   // data\cache\art
    std::wstring meta_cache;  // data\cache\meta
};

Paths &paths();
Settings &settings();
void init_paths_and_settings();
bool move_data_root(const std::wstring &new_root);

} // namespace vexel
