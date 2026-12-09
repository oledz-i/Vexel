#include "library.h"
#include "fsutil.h"
#include "settings.h"

#include <miniz.h>
#include <pugixml.hpp>

namespace vexel {

// ---------------------------------------------------------------------------
// LiveArea layout table (Vita screen coordinates). Same values as the real
// Vita layouts used by Vita3K, converted to top-left positions on 960x544.
// ---------------------------------------------------------------------------
static LiveLayout make_layout(float gx, float gy, std::initializer_list<std::tuple<const char *, float, float, float, float>> frames) {
    LiveLayout l;
    l.gate_x = 960.f - gx;
    l.gate_y = 544.f - gy;
    for (auto &[id, px, py, w, h] : frames)
        l.frames[id] = {960.f - px, 544.f - py, w, h};
    return l;
}

const LiveLayout &live_layout(const std::string &style) {
    static const std::map<std::string, LiveLayout> table = {
        {"a1", make_layout(620, 361, {{"frame1", 900, 414, 260, 260}, {"frame2", 320, 414, 260, 260}, {"frame3", 900, 154, 840, 150}})},
        {"a2", make_layout(620, 395, {{"frame1", 900, 404, 260, 400}, {"frame2", 320, 404, 260, 400}, {"frame3", 640, 204, 320, 200}})},
        {"a3", make_layout(620, 395, {{"frame1", 900, 414, 260, 200}, {"frame2", 320, 414, 260, 200}, {"frame3", 900, 214, 260, 210}, {"frame4", 640, 214, 320, 210}, {"frame5", 320, 214, 260, 210}})},
        {"a4", make_layout(620, 395, {{"frame1", 900, 414, 260, 200}, {"frame2", 320, 414, 260, 200}, {"frame3", 900, 214, 840, 70}, {"frame4", 900, 144, 840, 70}, {"frame5", 900, 74, 840, 70}})},
        {"a5", make_layout(380, 395, {{"frame1", 900, 412, 480, 68}, {"frame2", 900, 344, 480, 68}, {"frame3", 900, 276, 480, 68}, {"frame4", 900, 208, 480, 68}, {"frame5", 900, 140, 480, 68}, {"frame6", 900, 72, 480, 68}, {"frame7", 420, 214, 360, 210}})},
        {"browser", make_layout(381, 395, {{"frame1", 890, 405, 472, 50}, {"frame2", 890, 355, 472, 50}, {"frame3", 890, 305, 472, 50}, {"frame4", 890, 255, 472, 50}, {"frame5", 890, 205, 472, 50}, {"frame6", 890, 155, 472, 50}, {"frame7", 890, 105, 472, 50}, {"frame8", 890, 55, 472, 50}, {"frame9", 381, 223, 282, 108}, {"frame10", 381, 115, 282, 108}})},
        {"psmobile", make_layout(380, 345, {{"frame1", 866, 414, 446, 154}, {"frame2", 866, 249.5f, 446, 109}, {"frame3", 866, 119, 196, 58}, {"frame4", 866, 34, 772, 30}})},
    };
    auto it = table.find(style);
    return it != table.end() ? it->second : table.at("a1");
}

// ---------------------------------------------------------------------------
// PARAM.SFO
// ---------------------------------------------------------------------------
bool parse_sfo(const std::vector<uint8_t> &d, SfoData &out) {
    if (d.size() < 20 || memcmp(d.data(), "\0PSF", 4) != 0)
        return false;
    auto u32 = [&](size_t o) -> uint32_t { return o + 4 <= d.size() ? (uint32_t)d[o] | ((uint32_t)d[o + 1] << 8) | ((uint32_t)d[o + 2] << 16) | ((uint32_t)d[o + 3] << 24) : 0; };
    auto u16 = [&](size_t o) -> uint16_t { return o + 2 <= d.size() ? (uint16_t)(d[o] | (d[o + 1] << 8)) : 0; };
    uint32_t key_table = u32(8), data_table = u32(12), count = u32(16);
    for (uint32_t i = 0; i < count; ++i) {
        size_t e = 20 + (size_t)i * 16;
        if (e + 16 > d.size())
            break;
        uint16_t key_off = u16(e);
        uint16_t fmt = u16(e + 2);
        uint32_t len = u32(e + 4);
        uint32_t data_off = u32(e + 12);
        size_t kp = key_table + key_off;
        if (kp >= d.size())
            continue;
        std::string key((const char *)d.data() + kp, strnlen((const char *)d.data() + kp, d.size() - kp));
        size_t dp = (size_t)data_table + data_off;
        if (dp + len > d.size())
            continue;
        if (fmt == 0x0404) {
            out.ints[key] = u32(dp);
        } else {
            std::string v((const char *)d.data() + dp, len);
            while (!v.empty() && v.back() == '\0')
                v.pop_back();
            out.strings[key] = v;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// LiveArea template.xml
// ---------------------------------------------------------------------------
static std::string trim(std::string s) {
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == '\n' || c == '\r' || c == '\t'; }), s.end());
    size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// Does this element apply to the language? Handles <lang>, <exclude-lang>, <cntry lang="">.
static int lang_score(const pugi::xml_node &n, const std::string &lang) {
    bool has_lang = false;
    for (auto l : n.children("lang")) {
        has_lang = true;
        if (trim(l.text().as_string()) == lang)
            return 3;
    }
    for (auto c : n.children("cntry")) {
        has_lang = true;
        if (std::string(c.attribute("lang").as_string()) == lang)
            return 3;
    }
    for (auto x : n.children("exclude-lang")) {
        if (trim(x.text().as_string()) == lang)
            return -1;
        return 2;
    }
    if (std::string(n.attribute("default").as_string()) == "on")
        return 2;
    return has_lang ? 0 : 1;
}

static pugi::xml_node pick(const pugi::xml_node &parent, const char *name, const std::string &lang) {
    pugi::xml_node best;
    int best_score = -2;
    for (auto c : parent.children(name)) {
        int s = lang_score(c, lang);
        if (s > best_score) {
            best = c;
            best_score = s;
        }
    }
    return best;
}

static uint32_t parse_color(const std::string &c) {
    if (c.size() >= 7 && c[0] == '#') {
        uint32_t v = (uint32_t)strtoul(c.c_str() + 1, nullptr, 16);
        uint32_t r = (v >> 16) & 0xFF, g = (v >> 8) & 0xFF, b = v & 0xFF;
        return r | (g << 8) | (b << 16) | 0xFF000000u;
    }
    return 0xFFFFFFFFu;
}

bool load_livearea(const std::wstring &contents_dir, LiveArea &out, const std::string &lang) {
    out = {};
    out.dir = contents_dir;
    std::vector<uint8_t> xml;
    if (!fsx::read_file(fsx::join(contents_dir, L"template.xml"), xml) || xml.empty())
        return false;
    pugi::xml_document doc;
    if (!doc.load_buffer(xml.data(), xml.size()))
        return false;
    auto la = doc.child("livearea");
    if (!la)
        return false;
    out.style = la.attribute("style").as_string("a1");
    if (out.style.empty())
        out.style = "a1";

    if (auto bg = pick(la.child("livearea-background"), "image", lang))
        out.background = fsx::join(contents_dir, widen(trim(bg.text().as_string())));
    if (auto gate = pick(la.child("gate"), "startup-image", lang))
        out.gate = fsx::join(contents_dir, widen(trim(gate.text().as_string())));

    for (auto fr : la.children("frame")) {
        LiveFrame f;
        f.id = fr.attribute("id").as_string();
        f.autoflip_ms = fr.attribute("autoflip").as_ullong(0);
        // Keep the liveitems that match the language (or have no language rule)
        std::vector<pugi::xml_node> items;
        int best = -1;
        for (auto li : fr.children("liveitem"))
            best = std::max(best, lang_score(li, lang));
        for (auto li : fr.children("liveitem"))
            if (lang_score(li, lang) == best && best >= 0)
                items.push_back(li);
        for (auto li : items) {
            auto read_part = [&](const char *name, LiveItemPart &part) {
                auto n = li.child(name);
                if (!n)
                    return;
                std::string file = trim(n.text().as_string());
                if (!file.empty())
                    part.files.push_back(fsx::join(contents_dir, widen(file)));
                if (n.attribute("x")) {
                    part.x = n.attribute("x").as_int();
                    part.has_x = true;
                }
                if (n.attribute("y")) {
                    part.y = n.attribute("y").as_int();
                    part.has_y = true;
                }
                part.align = n.attribute("align").as_string();
                part.valign = n.attribute("valign").as_string();
                part.origin = n.attribute("origin").as_string();
            };
            read_part("background", f.background);
            read_part("image", f.image);
            if (auto t = li.child("text")) {
                f.text_align = t.attribute("align").as_string();
                f.text_valign = t.attribute("valign").as_string();
                for (auto s : t.children("str")) {
                    LiveStr ls;
                    ls.color = parse_color(s.attribute("color").as_string());
                    ls.size = s.attribute("size").as_float(18.f);
                    ls.text = s.text().as_string();
                    if (!ls.text.empty())
                        f.text.push_back(ls);
                }
            }
            if (auto tg = li.child("target"))
                f.target = trim(tg.text().as_string());
        }
        out.frames.push_back(std::move(f));
    }
    out.loaded = true;
    return true;
}

// ---------------------------------------------------------------------------
// Games
// ---------------------------------------------------------------------------
std::wstring Game::icon() const { return fsx::join(path, L"sce_sys\\icon0.png"); }
std::wstring Game::livearea_dir() const { return fsx::join(path, L"sce_sys\\livearea\\contents"); }

static Library g_library;
Library &library() { return g_library; }

static bool is_official_id(const std::string &id) {
    // PCSA/PCSB/PCSE/PCSF/PCSG/PCSH/PCSD/PCSC and VCJS etc. Homebrew uses arbitrary 9 char ids.
    static const char *prefixes[] = {"PCS", "VCJS", "VCAS", "VLJS", "VLJM", "VCKS", "NPXS", "NPNA", "NPUA", "NPEB"};
    for (auto p : prefixes)
        if (id.rfind(p, 0) == 0)
            return true;
    return false;
}

void Library::load_user_data(const GamePtr &g) {
    auto &s = settings();
    std::string k = "game." + g->title_id + ".";
    g->favorite = s.get_bool(k + "fav");
    g->play_seconds = (uint64_t)s.get_int(k + "time");
    g->last_played = (uint64_t)strtoull(s.get(k + "last", "0").c_str(), nullptr, 10);
}

GamePtr Library::load_game_dir(const std::wstring &dir) {
    std::vector<uint8_t> sfo;
    if (!fsx::read_file(fsx::join(dir, L"sce_sys\\param.sfo"), sfo))
        return nullptr;
    SfoData d;
    if (!parse_sfo(sfo, d))
        return nullptr;
    auto g = std::make_shared<Game>();
    g->path = dir;
    g->title_id = d.strings["TITLE_ID"];
    g->title = d.strings.count("TITLE") ? d.strings["TITLE"] : g->title_id;
    for (auto &c : g->title)
        if (c == '\n')
            c = ' ';
    g->short_title = d.strings.count("STITLE") ? d.strings["STITLE"] : g->title;
    g->version = d.strings["VERSION"];
    g->app_ver = d.strings["APP_VER"];
    g->category = d.strings["CATEGORY"];
    g->content_id = d.strings["CONTENT_ID"];
    if (g->title_id.empty())
        g->title_id = narrow(fsx::filename(dir));
    g->homebrew = !is_official_id(g->title_id);
    // Encrypted dump (NoNpDrm style): sce_pfs present and the license file next to it
    bool has_pfs = fsx::is_dir(fsx::join(dir, L"sce_pfs"));
    bool decrypted_marker = fsx::exists(fsx::join(dir, L"sce_sys\\vexel_decrypted"));
    // Games installed by Vexel (ux0:app) are already decrypted
    std::wstring installed_root = fsx::lower(fsx::join(paths().vita, L"ux0\\app"));
    if (fsx::lower(dir).rfind(installed_root, 0) == 0)
        decrypted_marker = true;
    if (has_pfs && !decrypted_marker && !g->homebrew) {
        g->state = GameState::NeedsDecrypt;
        g->status_text = "Encrypted dump: decrypting on add";
    }
    load_user_data(g);
    return g;
}

void Library::scan_folder(const std::wstring &dir, int depth, std::vector<GamePtr> &out) {
    if (fsx::exists(fsx::join(dir, L"sce_sys\\param.sfo"))) {
        if (auto g = load_game_dir(dir))
            out.push_back(g);
        return;
    }
    if (depth <= 0)
        return;
    for (auto &e : fsx::list_dir(dir)) {
        std::wstring p = fsx::join(dir, e.name);
        if (e.is_dir) {
            if (e.name == L"sce_pfs" || e.name == L"sce_module")
                continue;
            scan_folder(p, depth - 1, out);
        } else {
            std::wstring ext = fsx::extension_lower(e.name);
            if (ext == L".vpk") {
                auto g = std::make_shared<Game>();
                g->source = p;
                g->title = narrow(e.name.substr(0, e.name.size() - 4));
                g->short_title = g->title;
                g->title_id = "VPK:" + g->title;
                g->state = GameState::NeedsInstall;
                g->status_text = "Installing...";
                g->size_bytes = e.size;
                out.push_back(g);
            } else if (ext == L".pkg") {
                auto g = std::make_shared<Game>();
                g->source = p;
                g->title = narrow(e.name.substr(0, e.name.size() - 4));
                g->short_title = g->title;
                g->title_id = "PKG:" + g->title;
                g->state = GameState::NeedsInstall;
                g->status_text = "PKG waiting for the decrypt engine";
                g->size_bytes = e.size;
                out.push_back(g);
            }
        }
    }
}

std::vector<std::wstring> Library::folders() const {
    std::vector<std::wstring> out;
    for (auto &s : settings().get_list("library.folders"))
        out.push_back(widen(s));
    return out;
}

void Library::add_folder(const std::wstring &path) {
    auto list = settings().get_list("library.folders");
    std::string p = narrow(path);
    if (std::find(list.begin(), list.end(), p) == list.end())
        list.push_back(p);
    settings().set_list("library.folders", list);
    settings().save();
    start_scan();
}

void Library::remove_folder(const std::wstring &path) {
    auto list = settings().get_list("library.folders");
    list.erase(std::remove(list.begin(), list.end(), narrow(path)), list.end());
    settings().set_list("library.folders", list);
    settings().save();
    start_scan();
}

void Library::start_scan() {
    if (scanning_.exchange(true))
        return;
    if (thread_.joinable())
        thread_.join();
    thread_ = std::thread([this] { scan_thread(); });
}

void Library::scan_thread() {
    std::vector<GamePtr> found;
    // Installed games (internal Vexel storage)
    scan_folder(fsx::join(paths().vita, L"ux0\\app"), 1, found);
    for (auto &f : folders())
        scan_folder(f, 3, found);

    // Deduplicate by title id (first wins: installed copies come first)
    std::vector<GamePtr> unique;
    std::map<std::string, bool> seen;
    for (auto &g : found) {
        if (seen[g->title_id])
            continue;
        seen[g->title_id] = true;
        unique.push_back(g);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        games_ = unique;
    }
    ++generation_;
    log("Library: %zu entries", unique.size());

    // Install VPKs now, so games are ready before the player picks them
    for (auto &g : unique) {
        if (g->state == GameState::NeedsInstall && fsx::extension_lower(g->source) == L".vpk")
            install_vpk(g);
    }
    scanning_ = false;
    ++generation_;
}

// ---- VPK install (zip) straight from the USB drive ----
struct ZipFile {
    HANDLE h = INVALID_HANDLE_VALUE;
};
static size_t zip_read(void *opaque, mz_uint64 ofs, void *buf, size_t n) {
    auto *z = (ZipFile *)opaque;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)ofs;
    if (!SetFilePointerEx(z->h, li, nullptr, FILE_BEGIN))
        return 0;
    DWORD got = 0;
    ReadFile(z->h, buf, (DWORD)n, &got, nullptr);
    return got;
}
static size_t file_write(void *opaque, mz_uint64 ofs, const void *buf, size_t n) {
    HANDLE h = (HANDLE)opaque;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)ofs;
    SetFilePointerEx(h, li, nullptr, FILE_BEGIN);
    DWORD w = 0;
    WriteFile(h, buf, (DWORD)n, &w, nullptr);
    return w;
}

void Library::install_vpk(const GamePtr &g) {
    g->state = GameState::Installing;
    ++generation_;
    ZipFile zf;
    zf.h = CreateFile2FromAppW(g->source.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
    if (zf.h == INVALID_HANDLE_VALUE) {
        g->state = GameState::Broken;
        g->status_text = "Can't open the VPK";
        return;
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(zf.h, &size);
    mz_zip_archive zip{};
    zip.m_pRead = zip_read;
    zip.m_pIO_opaque = &zf;
    if (!mz_zip_reader_init(&zip, (mz_uint64)size.QuadPart, 0)) {
        CloseHandle(zf.h);
        g->state = GameState::Broken;
        g->status_text = "VPK is not a valid zip";
        return;
    }
    // Read the title id first
    std::string title_id;
    int sfo_idx = mz_zip_reader_locate_file(&zip, "sce_sys/param.sfo", nullptr, 0);
    if (sfo_idx >= 0) {
        size_t n = 0;
        void *p = mz_zip_reader_extract_to_heap(&zip, (mz_uint)sfo_idx, &n, 0);
        if (p) {
            std::vector<uint8_t> v((uint8_t *)p, (uint8_t *)p + n);
            mz_free(p);
            SfoData d;
            if (parse_sfo(v, d))
                title_id = d.strings["TITLE_ID"];
        }
    }
    if (title_id.empty()) {
        mz_zip_reader_end(&zip);
        CloseHandle(zf.h);
        g->state = GameState::Broken;
        g->status_text = "VPK has no param.sfo";
        return;
    }
    std::wstring dest = fsx::join(fsx::join(paths().vita, L"ux0\\app"), widen(title_id));
    mz_uint count = mz_zip_reader_get_num_files(&zip);
    bool ok = true;
    for (mz_uint i = 0; i < count && ok; ++i) {
        mz_zip_archive_file_stat st{};
        if (!mz_zip_reader_file_stat(&zip, i, &st))
            continue;
        std::wstring rel = widen(st.m_filename);
        std::replace(rel.begin(), rel.end(), L'/', L'\\');
        if (rel.find(L"..") != std::wstring::npos)
            continue;
        std::wstring out = fsx::join(dest, rel);
        if (st.m_is_directory) {
            fsx::make_dirs(out);
            continue;
        }
        fsx::make_dirs(fsx::parent(out));
        HANDLE h = CreateFile2FromAppW(out.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            ok = false;
            break;
        }
        ok = mz_zip_reader_extract_to_callback(&zip, i, file_write, h, 0);
        CloseHandle(h);
        g->progress = (float)(i + 1) / (float)count;
    }
    mz_zip_reader_end(&zip);
    CloseHandle(zf.h);
    if (!ok) {
        g->state = GameState::Broken;
        g->status_text = "Install failed (drive full?)";
        return;
    }
    // Swap the placeholder for the installed game
    if (auto installed = load_game_dir(dest)) {
        installed->status_text = "Installed";
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &e : games_)
            if (e == g)
                e = installed;
    }
    ++generation_;
}

std::vector<GamePtr> Library::games() {
    std::lock_guard<std::mutex> lock(mutex_);
    return games_;
}

std::vector<GamePtr> Library::sorted(SortMode mode, bool favorites_first, int filter) {
    auto list = games();
    std::vector<GamePtr> out;
    for (auto &g : list) {
        if (filter == 1 && !g->favorite)
            continue;
        if (filter == 2 && g->last_played == 0)
            continue;
        if (filter == 3 && !g->homebrew)
            continue;
        out.push_back(g);
    }
    std::stable_sort(out.begin(), out.end(), [&](const GamePtr &a, const GamePtr &b) {
        if (favorites_first && a->favorite != b->favorite)
            return a->favorite;
        switch (mode) {
        case SortMode::RecentlyPlayed:
            if (a->last_played != b->last_played)
                return a->last_played > b->last_played;
            break;
        case SortMode::PlayTime:
            if (a->play_seconds != b->play_seconds)
                return a->play_seconds > b->play_seconds;
            break;
        case SortMode::TitleId:
            return a->title_id < b->title_id;
        default:
            break;
        }
        return _stricmp(a->title.c_str(), b->title.c_str()) < 0;
    });
    return out;
}

GamePtr Library::find(const std::string &title_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &g : games_)
        if (g->title_id == title_id)
            return g;
    return nullptr;
}

void Library::set_favorite(const GamePtr &g, bool fav) {
    g->favorite = fav;
    settings().set_bool("game." + g->title_id + ".fav", fav);
    settings().save();
    ++generation_;
}

void Library::record_play(const GamePtr &g, uint64_t seconds) {
    g->play_seconds += seconds;
    g->last_played = (uint64_t)std::time(nullptr);
    settings().set_int("game." + g->title_id + ".time", (int)g->play_seconds);
    settings().set("game." + g->title_id + ".last", std::to_string(g->last_played));
    settings().save();
}

void Library::ensure_livearea(const GamePtr &g) {
    if (g->live.loaded || g->path.empty())
        return;
    static const char *langs[] = {"en", "ja", "fr", "es", "de", "it"};
    std::string lang = langs[std::clamp(settings().get_int("ui.lang", 0), 0, 5)];
    if (!load_livearea(g->livearea_dir(), g->live, lang)) {
        // Homebrew and games without LiveArea use the firmware's default LiveArea, like a real Vita
        std::wstring def = fsx::join(paths().vita, L"vs0\\data\\internal\\livearea\\default\\sce_sys\\livearea\\contents");
        if (!load_livearea(def, g->live, lang)) {
            g->live.loaded = true; // nothing to load; shell draws a plain gate
            g->live.style = "a1";
        }
    }
}

} // namespace vexel
