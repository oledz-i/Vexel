#include "art.h"
#include "fsutil.h"
#include "settings.h"
#include "ui.h"

#include <condition_variable>
#include <winrt/Windows.Data.Json.h>

using namespace winrt;
using namespace winrt::Windows::Web::Http;
using namespace winrt::Windows::Data::Json;

namespace vexel::art {

static std::mutex g_mutex;
static std::condition_variable g_cv;
static std::deque<std::function<void()>> g_jobs;
static std::thread g_thread;
static std::atomic<bool> g_quit{false};
static std::map<std::string, Meta> g_meta;
static std::map<std::string, bool> g_pending;          // title_id+kind -> in flight
static std::vector<std::string> g_libretro_index;      // libretro Named_Boxarts names
static bool g_libretro_loaded = false;
static std::string g_igdb_token;
static std::map<std::string, std::wstring> g_found; // title_id+kind -> art file on disk

static void post(std::function<void()> job) {
    std::lock_guard<std::mutex> l(g_mutex);
    g_jobs.push_back(std::move(job));
    g_cv.notify_one();
}

static void worker() {
    init_apartment(apartment_type::multi_threaded);
    while (!g_quit) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> l(g_mutex);
            g_cv.wait(l, [] { return g_quit || !g_jobs.empty(); });
            if (g_quit)
                break;
            job = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        try {
            job();
        } catch (...) {
            log("art: job failed");
        }
    }
}

void init() { g_thread = std::thread(worker); }

void shutdown() {
    g_quit = true;
    g_cv.notify_all();
    if (g_thread.joinable())
        g_thread.join();
}

// ---------------------------------------------------------------------------
// HTTP helpers (run on the worker thread)
// ---------------------------------------------------------------------------
static HttpClient &client() {
    static HttpClient c = [] {
        HttpClient h;
        h.DefaultRequestHeaders().UserAgent().TryParseAdd(L"Vexel/0.1 (Xbox)");
        return h;
    }();
    return c;
}

static bool http_get(const std::string &url, std::vector<uint8_t> &out, const std::vector<std::pair<std::wstring, std::wstring>> &headers = {}) {
    try {
        HttpRequestMessage req(HttpMethod::Get(), winrt::Windows::Foundation::Uri(widen(url)));
        for (auto &[k, v] : headers)
            req.Headers().TryAppendWithoutValidation(k, v);
        auto resp = client().SendRequestAsync(req).get();
        if (!resp.IsSuccessStatusCode())
            return false;
        auto buf = resp.Content().ReadAsBufferAsync().get();
        out.assign(buf.data(), buf.data() + buf.Length());
        return true;
    } catch (...) {
        return false;
    }
}

static bool http_post(const std::string &url, const std::string &body, std::vector<uint8_t> &out, const std::vector<std::pair<std::wstring, std::wstring>> &headers = {}) {
    try {
        HttpRequestMessage req(HttpMethod::Post(), winrt::Windows::Foundation::Uri(widen(url)));
        for (auto &[k, v] : headers)
            req.Headers().TryAppendWithoutValidation(k, v);
        req.Content(HttpStringContent(widen(body)));
        auto resp = client().SendRequestAsync(req).get();
        if (!resp.IsSuccessStatusCode())
            return false;
        auto buf = resp.Content().ReadAsBufferAsync().get();
        out.assign(buf.data(), buf.data() + buf.Length());
        return true;
    } catch (...) {
        return false;
    }
}

static std::string url_encode(const std::string &s) {
    std::string o;
    char buf[4];
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
            o += (char)c;
        else {
            snprintf(buf, sizeof(buf), "%%%02X", c);
            o += buf;
        }
    }
    return o;
}

static std::string sgdb_key() { return settings().get("art.steamgriddb_key"); }
bool has_steamgriddb_key() { return !sgdb_key().empty(); }
bool has_igdb_keys() { return !settings().get("meta.igdb_client_id").empty() && !settings().get("meta.igdb_client_secret").empty(); }

static std::optional<JsonObject> sgdb(const std::string &path) {
    if (!has_steamgriddb_key())
        return std::nullopt;
    std::vector<uint8_t> body;
    if (!http_get("https://www.steamgriddb.com/api/v2" + path, body, {{L"Authorization", widen("Bearer " + sgdb_key())}}))
        return std::nullopt;
    JsonObject obj{nullptr};
    if (!JsonObject::TryParse(widen(std::string(body.begin(), body.end())), obj))
        return std::nullopt;
    return obj;
}

static std::string clean_title(std::string t) {
    // Drop trademark symbols and bracketed region tags for searching
    std::string out;
    for (size_t i = 0; i < t.size(); ++i) {
        unsigned char c = (unsigned char)t[i];
        if (c == 0xE2 && i + 2 < t.size() && (unsigned char)t[i + 1] == 0x84 && (unsigned char)t[i + 2] == 0xA2) { // (TM)
            i += 2;
            continue;
        }
        if (c == 0xC2 && i + 1 < t.size() && ((unsigned char)t[i + 1] == 0xAE || (unsigned char)t[i + 1] == 0xA9)) { // (R) (C)
            i += 1;
            continue;
        }
        out += (char)c;
    }
    return out;
}

static std::string norm(const std::string &s) {
    std::string o;
    for (unsigned char c : s)
        if (isalnum(c))
            o += (char)tolower(c);
    return o;
}

// ---------------------------------------------------------------------------
// Cover / hero download
// ---------------------------------------------------------------------------
static std::wstring art_file(const GamePtr &g, const char *kind) {
    return fsx::join(paths().art_cache, widen(g->title_id + "_" + kind + ".img"));
}

static int sgdb_match(const GamePtr &g) {
    std::string key = "art." + g->title_id + ".sgdb";
    int id = settings().get_int(key, 0);
    if (id)
        return id;
    auto res = sgdb("/search/autocomplete/" + url_encode(clean_title(g->title)));
    if (!res)
        return 0;
    auto data = res->GetNamedArray(L"data", JsonArray());
    if (data.Size() == 0)
        return 0;
    id = (int)data.GetObjectAt(0).GetNamedNumber(L"id", 0);
    if (id) {
        settings().set_int(key, id);
        settings().save();
    }
    return id;
}

static bool download_to(const std::string &url, const std::wstring &dest) {
    std::vector<uint8_t> bytes;
    if (!http_get(url, bytes) || bytes.size() < 64)
        return false;
    return fsx::write_file(dest, bytes.data(), bytes.size());
}

static void load_libretro_index() {
    if (g_libretro_loaded)
        return;
    g_libretro_loaded = true;
    std::vector<uint8_t> html;
    if (!http_get("https://thumbnails.libretro.com/Sony%20-%20PlayStation%20Vita/Named_Boxarts/", html))
        return;
    std::string s(html.begin(), html.end());
    size_t p = 0;
    while ((p = s.find("href=\"", p)) != std::string::npos) {
        p += 6;
        size_t e = s.find('"', p);
        if (e == std::string::npos)
            break;
        std::string name = s.substr(p, e - p);
        if (name.size() > 4 && name.substr(name.size() - 4) == ".png") {
            // URL-decode %20 etc
            std::string dec;
            for (size_t i = 0; i < name.size(); ++i) {
                if (name[i] == '%' && i + 2 < name.size()) {
                    dec += (char)strtol(name.substr(i + 1, 2).c_str(), nullptr, 16);
                    i += 2;
                } else
                    dec += name[i];
            }
            g_libretro_index.push_back(dec.substr(0, dec.size() - 4));
        }
        p = e;
    }
    log("libretro: %zu Vita covers indexed", g_libretro_index.size());
}

static bool libretro_cover(const GamePtr &g, const std::wstring &dest) {
    load_libretro_index();
    std::string want = norm(clean_title(g->title));
    if (want.empty())
        return false;
    std::string best;
    int best_score = 0;
    for (auto &n : g_libretro_index) {
        std::string base = n.substr(0, n.find(" ("));
        std::string nb = norm(base);
        int score = 0;
        if (nb == want)
            score = 100;
        else if (nb.rfind(want, 0) == 0 || want.rfind(nb, 0) == 0)
            score = 60 - (int)std::abs((int)nb.size() - (int)want.size());
        if (score > 0 && n.find("(USA") != std::string::npos)
            score += 5;
        if (score > best_score) {
            best_score = score;
            best = n;
        }
    }
    if (best.empty() || best_score < 40)
        return false;
    return download_to("https://thumbnails.libretro.com/Sony%20-%20PlayStation%20Vita/Named_Boxarts/" + url_encode(best) + ".png", dest);
}

static bool fetch_kind_impl(GamePtr g, std::string kind) {
    std::wstring dest = art_file(g, kind.c_str());
    // A picked image always wins
    std::string picked = settings().get("art." + g->title_id + "." + kind);
    if (!picked.empty() && download_to(picked, dest))
        return true;
    if (has_steamgriddb_key()) {
        if (int id = sgdb_match(g)) {
            std::string path = kind == "grid" ? "/grids/game/" + std::to_string(id) + "?dimensions=600x900,342x482,660x930" : "/heroes/game/" + std::to_string(id);
            if (auto res = sgdb(path)) {
                auto data = res->GetNamedArray(L"data", JsonArray());
                if (data.Size() > 0) {
                    std::string url = narrow(std::wstring(data.GetObjectAt(0).GetNamedString(L"url", L"")));
                    if (!url.empty() && download_to(url, dest))
                        return true;
                }
            }
        }
    }
    if (kind == "grid" && settings().get_bool("art.libretro", true))
        return libretro_cover(g, dest);
    return false;
}

static void fetch_kind(GamePtr g, std::string kind) {
    if (fetch_kind_impl(g, kind)) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_found[g->title_id + kind] = art_file(g, kind.c_str());
    }
}

static std::wstring get_art(const GamePtr &g, const char *kind) {
    if (g->title_id.rfind("VPK:", 0) == 0 || g->title_id.rfind("PKG:", 0) == 0)
        return {};
    std::string key = g->title_id + kind;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        auto it = g_found.find(key);
        if (it != g_found.end())
            return it->second;
        if (g_pending[key])
            return {};
        g_pending[key] = true;
    }
    std::wstring f = art_file(g, kind);
    if (fsx::exists(f)) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_found[key] = f;
        return f;
    }
    std::string k = kind;
    post([g, k] { fetch_kind(g, k); });
    return {};
}

std::wstring cover(const GamePtr &g) { return get_art(g, "grid"); }
std::wstring hero(const GamePtr &g) { return get_art(g, "hero"); }

// ---------------------------------------------------------------------------
// Metadata (IGDB, needs a free Twitch developer key)
// ---------------------------------------------------------------------------
static bool igdb_token() {
    if (!g_igdb_token.empty())
        return true;
    std::vector<uint8_t> body;
    std::string url = "https://id.twitch.tv/oauth2/token?client_id=" + url_encode(settings().get("meta.igdb_client_id")) +
                      "&client_secret=" + url_encode(settings().get("meta.igdb_client_secret")) + "&grant_type=client_credentials";
    if (!http_post(url, "", body))
        return false;
    JsonObject o{nullptr};
    if (!JsonObject::TryParse(widen(std::string(body.begin(), body.end())), o))
        return false;
    g_igdb_token = narrow(std::wstring(o.GetNamedString(L"access_token", L"")));
    return !g_igdb_token.empty();
}

static void fetch_meta(GamePtr g) {
    Meta m;
    std::wstring cache = fsx::join(paths().meta_cache, widen(g->title_id + ".json"));
    std::string json = fsx::read_text(cache);
    if (json.empty() && has_igdb_keys() && igdb_token()) {
        std::string q = "search \"" + clean_title(g->title) + "\"; fields name,summary,aggregated_rating,rating,first_release_date,genres.name,involved_companies.company.name,involved_companies.developer; where platforms = (46); limit 1;";
        std::vector<uint8_t> body;
        if (http_post("https://api.igdb.com/v4/games", q, body, {{L"Client-ID", widen(settings().get("meta.igdb_client_id"))}, {L"Authorization", widen("Bearer " + g_igdb_token)}})) {
            json = std::string(body.begin(), body.end());
            if (json.size() > 4)
                fsx::write_text(cache, json);
        }
    }
    JsonArray arr{nullptr};
    if (!json.empty() && JsonArray::TryParse(widen(json), arr) && arr.Size() > 0) {
        auto o = arr.GetObjectAt(0);
        m.name = narrow(std::wstring(o.GetNamedString(L"name", L"")));
        m.summary = narrow(std::wstring(o.GetNamedString(L"summary", L"")));
        if (o.HasKey(L"aggregated_rating"))
            m.critic = (int)std::lround(o.GetNamedNumber(L"aggregated_rating", -1));
        if (o.HasKey(L"rating"))
            m.user = (int)std::lround(o.GetNamedNumber(L"rating", -1));
        if (o.HasKey(L"first_release_date")) {
            time_t t = (time_t)o.GetNamedNumber(L"first_release_date", 0);
            tm tmv{};
            gmtime_s(&tmv, &t);
            char buf[32];
            strftime(buf, sizeof(buf), "%b %d, %Y", &tmv);
            m.release = buf;
        }
        if (o.HasKey(L"genres")) {
            auto gs = o.GetNamedArray(L"genres");
            for (uint32_t i = 0; i < gs.Size() && i < 3; ++i) {
                if (!m.genres.empty())
                    m.genres += ", ";
                m.genres += narrow(std::wstring(gs.GetObjectAt(i).GetNamedString(L"name", L"")));
            }
        }
        if (o.HasKey(L"involved_companies")) {
            auto cs = o.GetNamedArray(L"involved_companies");
            for (uint32_t i = 0; i < cs.Size(); ++i) {
                auto c = cs.GetObjectAt(i);
                if (c.GetNamedBoolean(L"developer", false) && c.HasKey(L"company")) {
                    m.developer = narrow(std::wstring(c.GetNamedObject(L"company").GetNamedString(L"name", L"")));
                    break;
                }
            }
        }
        m.source = "IGDB";
        m.loaded = true;
    } else {
        m.failed = true;
    }
    std::lock_guard<std::mutex> l(g_mutex);
    g_meta[g->title_id] = m;
}

Meta meta(const GamePtr &g) {
    {
        std::lock_guard<std::mutex> l(g_mutex);
        auto it = g_meta.find(g->title_id);
        if (it != g_meta.end())
            return it->second;
        g_meta[g->title_id] = Meta{};
        if (g_pending[g->title_id + "meta"])
            return {};
        g_pending[g->title_id + "meta"] = true;
    }
    post([g] { fetch_meta(g); });
    return {};
}

// ---------------------------------------------------------------------------
// Picker
// ---------------------------------------------------------------------------
void search(const std::string &term, std::function<void(std::vector<Match>)> done) {
    post([term, done] {
        std::vector<Match> out;
        if (auto res = sgdb("/search/autocomplete/" + url_encode(clean_title(term)))) {
            auto data = res->GetNamedArray(L"data", JsonArray());
            for (uint32_t i = 0; i < data.Size() && i < 12; ++i) {
                auto o = data.GetObjectAt(i);
                Match m;
                m.id = (int)o.GetNamedNumber(L"id", 0);
                m.name = narrow(std::wstring(o.GetNamedString(L"name", L"")));
                if (o.HasKey(L"release_date") && o.GetNamedValue(L"release_date").ValueType() == JsonValueType::Number) {
                    time_t t = (time_t)o.GetNamedNumber(L"release_date", 0);
                    tm tmv{};
                    gmtime_s(&tmv, &t);
                    m.year = std::to_string(1900 + tmv.tm_year);
                }
                out.push_back(m);
            }
        }
        done(out);
    });
}

void candidates(int game_id, Kind kind, std::function<void(std::vector<Candidate>)> done) {
    post([game_id, kind, done] {
        std::vector<Candidate> out;
        std::string path;
        switch (kind) {
        case Kind::Grid: path = "/grids/game/" + std::to_string(game_id) + "?dimensions=600x900,342x482,660x930"; break;
        case Kind::Hero: path = "/heroes/game/" + std::to_string(game_id); break;
        case Kind::Logo: path = "/logos/game/" + std::to_string(game_id); break;
        case Kind::Icon: path = "/icons/game/" + std::to_string(game_id); break;
        }
        if (auto res = sgdb(path)) {
            auto data = res->GetNamedArray(L"data", JsonArray());
            for (uint32_t i = 0; i < data.Size() && i < 24; ++i) {
                auto o = data.GetObjectAt(i);
                Candidate c;
                c.url = narrow(std::wstring(o.GetNamedString(L"url", L"")));
                c.thumb = narrow(std::wstring(o.GetNamedString(L"thumb", L"")));
                c.width = (int)o.GetNamedNumber(L"width", 0);
                c.height = (int)o.GetNamedNumber(L"height", 0);
                http_get(c.thumb.empty() ? c.url : c.thumb, c.thumb_bytes);
                out.push_back(std::move(c));
            }
        }
        done(out);
    });
}

void choose(const GamePtr &g, Kind kind, const Candidate &c, std::function<void(bool)> done) {
    std::string k = kind == Kind::Grid ? "grid" : kind == Kind::Hero ? "hero" : kind == Kind::Logo ? "logo" : "icon";
    settings().set("art." + g->title_id + "." + k, c.url);
    settings().save();
    std::string url = c.url;
    post([g, k, url, done] {
        std::wstring dest = art_file(g, k.c_str());
        bool ok = download_to(url, dest);
        if (ok) {
            ui::drop_image(dest);
            std::lock_guard<std::mutex> l(g_mutex);
            g_found[g->title_id + k] = dest;
        }
        done(ok);
    });
}

void retry_all() {
    std::lock_guard<std::mutex> l(g_mutex);
    g_pending.clear();
    g_found.clear();
    for (auto it = g_meta.begin(); it != g_meta.end();)
        it = it->second.loaded ? std::next(it) : g_meta.erase(it);
    g_igdb_token.clear();
}

void set_match(const GamePtr &g, int sgdb_id) {
    settings().set_int("art." + g->title_id + ".sgdb", sgdb_id);
    settings().save();
}

void refresh(const GamePtr &g) {
    for (const char *k : {"grid", "hero"}) {
        std::wstring f = art_file(g, k);
        fsx::remove_file(f);
        ui::drop_image(f);
        std::lock_guard<std::mutex> l(g_mutex);
        g_pending.erase(g->title_id + k);
        g_found.erase(g->title_id + k);
    }
    fsx::remove_file(fsx::join(paths().meta_cache, widen(g->title_id + ".json")));
    std::lock_guard<std::mutex> l(g_mutex);
    g_meta.erase(g->title_id);
    g_pending.erase(g->title_id + "meta");
}

} // namespace vexel::art
