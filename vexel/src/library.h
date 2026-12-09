#pragma once
#include "pch.h"

namespace vexel {

// ---- LiveArea (parsed from sce_sys/livearea/contents/template.xml) ----
struct LiveStr {
    uint32_t color = 0xFFFFFFFF; // RGBA
    float size = 18.f;
    std::string text;
};

struct LiveItemPart {
    std::vector<std::wstring> files; // cycled with autoflip
    int x = 0, y = 0;
    bool has_x = false, has_y = false;
    std::string align, valign, origin;
};

struct LiveFrame {
    std::string id;
    uint64_t autoflip_ms = 0;
    LiveItemPart background;
    LiveItemPart image;
    std::vector<LiveStr> text;
    std::string text_align, text_valign;
    std::string target; // URL or app link, shown only
};

struct LiveArea {
    bool loaded = false;
    std::string style = "a1";
    std::wstring dir; // contents folder
    std::wstring background;
    std::wstring gate;
    std::vector<LiveFrame> frames;
};

// Positions on a 960x544 Vita screen (same layout table the real LiveArea uses)
struct LiveLayoutFrame {
    float x, y, w, h; // top-left in Vita pixels
};
struct LiveLayout {
    float gate_x, gate_y; // top-left of the 280x158 gate
    std::map<std::string, LiveLayoutFrame> frames;
};
const LiveLayout &live_layout(const std::string &style);

// ---- Games ----
enum class GameState {
    Ready,          // decrypted and installed, can boot
    NeedsInstall,   // VPK/PKG found, will be installed
    Installing,
    NeedsDecrypt,   // encrypted dump (sce_pfs) with a license
    Broken,
};

struct Game {
    std::string title_id;
    std::string title;
    std::string short_title;
    std::string version;
    std::string app_ver;
    std::string category; // gd, gp, ...
    std::string content_id;
    bool homebrew = false;
    std::wstring path;      // folder that contains sce_sys
    std::wstring source;    // original file for VPK/PKG
    GameState state = GameState::Ready;
    float progress = 0.f;   // install/decrypt progress
    std::string status_text;
    uint64_t size_bytes = 0;

    std::wstring icon() const;
    std::wstring livearea_dir() const;
    LiveArea live; // filled on demand

    // user data (from settings)
    bool favorite = false;
    uint64_t play_seconds = 0;
    uint64_t last_played = 0;
};
using GamePtr = std::shared_ptr<Game>;

struct SfoData {
    std::map<std::string, std::string> strings;
    std::map<std::string, uint32_t> ints;
};
bool parse_sfo(const std::vector<uint8_t> &data, SfoData &out);
bool load_livearea(const std::wstring &contents_dir, LiveArea &out, const std::string &lang = "en");

enum class SortMode { Title, RecentlyPlayed, PlayTime, TitleId };

class Library {
public:
    ~Library() {
        if (thread_.joinable())
            thread_.join();
    }
    void start_scan();                 // async rescan of all paths
    bool scanning() const { return scanning_; }
    std::vector<GamePtr> games();      // snapshot (thread safe)
    std::vector<GamePtr> sorted(SortMode mode, bool favorites_first, int filter /*0 all,1 fav,2 recent,3 homebrew*/);
    GamePtr find(const std::string &title_id);

    std::vector<std::wstring> folders() const;
    void add_folder(const std::wstring &path);
    void remove_folder(const std::wstring &path);

    void set_favorite(const GamePtr &g, bool fav);
    void record_play(const GamePtr &g, uint64_t seconds);
    void ensure_livearea(const GamePtr &g);

    uint64_t generation() const { return generation_; } // bumps when list changes

private:
    void scan_thread();
    void scan_folder(const std::wstring &dir, int depth, std::vector<GamePtr> &out);
    GamePtr load_game_dir(const std::wstring &dir);
    void install_vpk(const GamePtr &g);
    void load_user_data(const GamePtr &g);

    mutable std::mutex mutex_;
    std::vector<GamePtr> games_;
    std::atomic<bool> scanning_{false};
    std::atomic<uint64_t> generation_{0};
    std::thread thread_;
};

Library &library();

} // namespace vexel
