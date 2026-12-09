#include "themes.h"
#include "fsutil.h"
#include "settings.h"

#include <pugixml.hpp>

namespace vexel {

static std::vector<VitaTheme> g_themes;
static std::mutex g_mutex;

static std::string child_text(const pugi::xml_node &n, const char *name) {
    std::string s = n.child(name).text().as_string();
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

static std::string localized(const pugi::xml_node &n) {
    std::string en = child_text(n, "m_en");
    if (!en.empty())
        return en;
    return child_text(n, "m_default");
}

static uint32_t parse_color(std::string v) {
    if (v.empty())
        return 0;
    if (v[0] == '#')
        v.erase(0, 1);
    else if (v.rfind("0x", 0) == 0 || v.rfind("0X", 0) == 0)
        v.erase(0, 2);
    unsigned long long x = strtoull(v.c_str(), nullptr, 16);
    uint32_t a = 255, r, g, b;
    if (v.size() <= 6) {
        r = (x >> 16) & 0xFF;
        g = (x >> 8) & 0xFF;
        b = x & 0xFF;
    } else { // AARRGGBB
        a = (x >> 24) & 0xFF;
        r = (x >> 16) & 0xFF;
        g = (x >> 8) & 0xFF;
        b = x & 0xFF;
    }
    return r | (g << 8) | (b << 16) | (a << 24);
}

static std::wstring asset(const std::wstring &dir, const std::string &rel) {
    if (rel.empty())
        return {};
    std::wstring r = widen(rel);
    std::replace(r.begin(), r.end(), L'/', L'\\');
    while (!r.empty() && r[0] == L'\\')
        r.erase(0, 1);
    if (r.find(L"..") != std::wstring::npos)
        return {};
    std::wstring p = fsx::join(dir, r);
    return fsx::exists(p) ? p : std::wstring();
}

static std::optional<VitaTheme> load_theme(const std::wstring &dir) {
    std::vector<uint8_t> xml;
    if (!fsx::read_file(fsx::join(dir, L"theme.xml"), xml))
        return std::nullopt;
    pugi::xml_document doc;
    if (!doc.load_buffer(xml.data(), xml.size()))
        return std::nullopt;
    auto root = doc.child("theme");
    if (!root)
        return std::nullopt;
    VitaTheme t;
    t.dir = dir;
    auto info = root.child("InfomationProperty");
    auto home = root.child("HomeProperty");
    auto bar = root.child("InfomationBarProperty");
    t.id = child_text(info, "m_contentId");
    if (t.id.empty())
        t.id = narrow(fsx::filename(dir));
    t.title = localized(info.child("m_title"));
    if (t.title.empty())
        t.title = t.id;
    t.provider = localized(info.child("m_provider"));
    t.preview = asset(dir, child_text(info, "m_homePreviewFilePath"));
    if (t.preview.empty())
        t.preview = asset(dir, child_text(info, "m_packageImageFilePath"));
    t.bgm = asset(dir, child_text(home, "m_bgmFilePath"));
    t.bar_color = parse_color(child_text(bar, "m_barColor"));
    for (auto c : home.child("m_bgParam").children()) {
        pugi::xml_node bp = std::string(c.name()) == "BackgroundParam" ? c : c.child("BackgroundParam");
        if (!bp)
            bp = c;
        std::wstring img = asset(dir, child_text(bp, "m_imageFilePath"));
        if (!img.empty())
            t.backgrounds.push_back(img);
        if (!t.font_color)
            t.font_color = parse_color(child_text(bp, "m_fontColor"));
    }
    return t;
}

std::vector<VitaTheme> scan_themes() {
    std::vector<VitaTheme> out;
    auto scan_dir = [&](const std::wstring &root) {
        for (auto &e : fsx::list_dir(root)) {
            if (!e.is_dir)
                continue;
            if (auto t = load_theme(fsx::join(root, e.name)))
                out.push_back(*t);
        }
    };
    scan_dir(fsx::join(paths().vita, L"ux0\\theme"));
    scan_dir(paths().themes_drop);
    return out;
}

void reload_themes() {
    auto t = scan_themes();
    std::lock_guard<std::mutex> l(g_mutex);
    g_themes = std::move(t);
}

const std::vector<VitaTheme> &themes() { return g_themes; }

const VitaTheme *active_theme() {
    std::string id = settings().get("theme.active");
    if (id.empty())
        return nullptr;
    for (auto &t : g_themes)
        if (t.id == id)
            return &t;
    return nullptr;
}

static void find_audio(const std::wstring &dir, int depth, std::vector<std::wstring> &out) {
    for (auto &e : fsx::list_dir(dir)) {
        std::wstring p = fsx::join(dir, e.name);
        if (e.is_dir) {
            if (depth > 0)
                find_audio(p, depth - 1, out);
        } else {
            std::wstring ext = fsx::extension_lower(e.name);
            std::wstring name = fsx::lower(e.name);
            // Music-length AT9s only (skip short system sound effects)
            if (ext == L".at9" && e.size > 400 * 1024 && (name.find(L"bgm") != std::wstring::npos || name.find(L"music") != std::wstring::npos || e.size > 1024 * 1024))
                out.push_back(p);
        }
    }
}

std::vector<std::wstring> vita_music_files() {
    std::vector<std::wstring> out;
    std::vector<VitaTheme> copy;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        copy = g_themes;
    }
    // The active theme's BGM comes first, like on a real Vita
    std::string active = settings().get("theme.active");
    for (auto &t : copy)
        if (t.id == active && !t.bgm.empty())
            out.push_back(t.bgm);
    for (auto &t : copy)
        if (!t.bgm.empty() && std::find(out.begin(), out.end(), t.bgm) == out.end())
            out.push_back(t.bgm);
    // Firmware music (installed system apps and data)
    find_audio(fsx::join(paths().vita, L"vs0\\data\\internal"), 4, out);
    find_audio(fsx::join(paths().vita, L"vs0\\app"), 3, out);
    return out;
}

} // namespace vexel
