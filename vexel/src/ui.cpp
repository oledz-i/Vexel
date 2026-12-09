#include "ui.h"
#include "fsutil.h"
#include "image.h"

#include <condition_variable>
#include <imgui_impl_dx12.h>

namespace vexel::ui {

static Fonts g_fonts;
Fonts &fonts() { return g_fonts; }

static float g_scale = 1.f;
static ImVec2 g_screen = {1920, 1080};

float scale() { return g_scale; }
float S(float v) { return v * g_scale; }
ImVec2 S(float x, float y) { return ImVec2(x * g_scale, y * g_scale); }
ImVec2 screen() { return g_screen; }

double now() {
    static auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// ---------------------------------------------------------------------------
// Image cache with background decoding
// ---------------------------------------------------------------------------
struct CacheEntry {
    TexturePtr tex;
    bool queued = false;
    bool failed = false;
    double last_used = 0;
};

static std::mutex g_cache_mutex;
static std::unordered_map<std::string, CacheEntry> g_cache;
struct Job {
    std::string key;
    std::wstring path;
    std::vector<uint8_t> bytes;
    int max_dim;
};
static std::deque<Job> g_jobs;
static std::condition_variable g_jobs_cv;
static std::vector<std::thread> g_workers;
static std::atomic<bool> g_quit{false};

static void worker() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!g_quit) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(g_cache_mutex);
            g_jobs_cv.wait(lock, [] { return g_quit || !g_jobs.empty(); });
            if (g_quit)
                break;
            job = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        Image img;
        bool ok = job.bytes.empty() ? load_image_file(job.path, img, job.max_dim) : decode_image(job.bytes.data(), job.bytes.size(), img, job.max_dim);
        TexturePtr tex = ok ? gpu().create_texture_rgba(img.rgba.data(), img.width, img.height) : nullptr;
        std::lock_guard<std::mutex> lock(g_cache_mutex);
        auto &e = g_cache[job.key];
        e.tex = tex;
        e.failed = !tex;
        e.queued = false;
    }
    CoUninitialize();
}

static TexturePtr request(const std::string &key, Job &&job) {
    std::lock_guard<std::mutex> lock(g_cache_mutex);
    auto &e = g_cache[key];
    e.last_used = now();
    if (e.tex || e.failed || e.queued)
        return e.tex;
    e.queued = true;
    job.key = key;
    g_jobs.push_back(std::move(job));
    g_jobs_cv.notify_one();
    return nullptr;
}

TexturePtr image(const std::wstring &path, int max_dim) {
    if (path.empty())
        return nullptr;
    std::string key = narrow(path) + "#" + std::to_string(max_dim);
    Job j;
    j.path = path;
    j.max_dim = max_dim;
    return request(key, std::move(j));
}

TexturePtr image_from_memory(const std::string &key, const std::vector<uint8_t> &bytes, int max_dim) {
    Job j;
    j.bytes = bytes;
    j.max_dim = max_dim;
    return request("mem:" + key, std::move(j));
}

void drop_image(const std::wstring &path) {
    std::lock_guard<std::mutex> lock(g_cache_mutex);
    std::string prefix = narrow(path) + "#";
    for (auto it = g_cache.begin(); it != g_cache.end();) {
        if (it->first.rfind(prefix, 0) == 0 && !it->second.queued)
            it = g_cache.erase(it);
        else
            ++it;
    }
}

void image_cache_trim() {
    // Free images not used for a while (keeps VRAM low with big libraries)
    std::lock_guard<std::mutex> lock(g_cache_mutex);
    double t = now();
    for (auto it = g_cache.begin(); it != g_cache.end();) {
        if (!it->second.queued && t - it->second.last_used > 90.0)
            it = g_cache.erase(it);
        else
            ++it;
    }
}

// ---------------------------------------------------------------------------
// ImGui
// ---------------------------------------------------------------------------
static void srv_alloc(ImGui_ImplDX12_InitInfo *, D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpuh) {
    gpu().alloc_srv(cpu, gpuh);
}
static void srv_free(ImGui_ImplDX12_InitInfo *, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
    gpu().free_srv(cpu);
}

static ImFont *load_font(const wchar_t *file) {
    std::vector<uint8_t> data;
    if (!fsx::read_file(fsx::join(fsx::install_dir(), std::wstring(L"Assets\\") + file), data) || data.empty())
        return nullptr;
    void *mem = IM_ALLOC(data.size());
    memcpy(mem, data.data(), data.size());
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(mem, (int)data.size(), 32.f, &cfg);
}

bool init(float) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;

    g_fonts.body = load_font(L"Roboto-Medium.ttf");
    if (!g_fonts.body)
        g_fonts.body = io.Fonts->AddFontDefault();
    g_fonts.title = g_fonts.body;

    ImGui_ImplDX12_InitInfo info;
    info.Device = gpu().device();
    info.CommandQueue = gpu().queue();
    info.NumFramesInFlight = Gpu::kFrames;
    info.RTVFormat = Gpu::kFormat;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.SrvDescriptorHeap = gpu().srv_heap();
    info.SrvDescriptorAllocFn = srv_alloc;
    info.SrvDescriptorFreeFn = srv_free;
    if (!ImGui_ImplDX12_Init(&info))
        return false;

    unsigned n = std::max(2u, std::min(4u, std::thread::hardware_concurrency() / 2));
    for (unsigned i = 0; i < n; ++i)
        g_workers.emplace_back(worker);
    return true;
}

void shutdown() {
    g_quit = true;
    g_jobs_cv.notify_all();
    for (auto &t : g_workers)
        if (t.joinable())
            t.join();
    {
        std::lock_guard<std::mutex> lock(g_cache_mutex);
        g_cache.clear();
    }
    ImGui_ImplDX12_Shutdown();
    ImGui::DestroyContext();
}

void new_frame(float dt, uint32_t width, uint32_t height) {
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)width, (float)height);
    io.DeltaTime = dt > 0.f ? dt : 1.f / 60.f;
    g_screen = io.DisplaySize;
    g_scale = std::min(width / 1920.f, height / 1080.f);
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();
}

void render(ID3D12GraphicsCommandList *list) {
    ImGui::Render();
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), list);
}

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
ImVec2 text_size(float size, const std::string &s, float wrap) {
    return g_fonts.body->CalcTextSizeA(S(size), FLT_MAX, wrap, s.c_str());
}

void text(ImDrawList *dl, float size, ImVec2 pos, ImU32 col, const std::string &s, float wrap) {
    dl->AddText(g_fonts.body, S(size), pos, col, s.c_str(), nullptr, wrap);
}

void text_shadow(ImDrawList *dl, float size, ImVec2 pos, ImU32 col, const std::string &s, float wrap) {
    float a = ((col >> IM_COL32_A_SHIFT) & 0xFF) / 255.f;
    dl->AddText(g_fonts.body, S(size), ImVec2(pos.x + S(2), pos.y + S(2)), IM_COL32(0, 0, 0, (int)(150 * a)), s.c_str(), nullptr, wrap);
    dl->AddText(g_fonts.body, S(size), pos, col, s.c_str(), nullptr, wrap);
}

void text_centered(ImDrawList *dl, float size, ImVec2 center, ImU32 col, const std::string &s) {
    ImVec2 ts = text_size(size, s);
    text(dl, size, ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f), col, s);
}

std::string ellipsize(float size, const std::string &s, float max_w) {
    if (text_size(size, s).x <= max_w)
        return s;
    std::string t = s;
    while (!t.empty() && text_size(size, t + "...").x > max_w) {
        t.pop_back();
        while (!t.empty() && (t.back() & 0xC0) == 0x80) // don't cut UTF-8 sequences
            t.pop_back();
    }
    return t + "...";
}

// ---------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------
float approach(float cur, float target, float speed, float dt) {
    float k = 1.f - std::exp(-speed * dt);
    float v = cur + (target - cur) * k;
    return std::fabs(target - v) < 0.0005f ? target : v;
}
float ease_out(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return 1.f - (1.f - t) * (1.f - t) * (1.f - t);
}
float ease_in_out(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t < 0.5f ? 4 * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 3.f) / 2.f;
}

static std::unordered_map<std::string, float> g_anims;
float &anim(const std::string &id, float init) {
    auto it = g_anims.find(id);
    if (it == g_anims.end())
        it = g_anims.emplace(id, init).first;
    return it->second;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
void rounded_image(ImDrawList *dl, const TexturePtr &tex, ImVec2 a, ImVec2 b, float rounding, ImU32 tint) {
    if (!tex)
        return;
    dl->AddImageRounded(ImTextureRef(tex->id()), a, b, ImVec2(0, 0), ImVec2(1, 1), tint, rounding);
}

void cover_image(ImDrawList *dl, const TexturePtr &tex, ImVec2 a, ImVec2 b, float rounding, ImU32 tint) {
    if (!tex)
        return;
    // Crop to fill the box (like CSS object-fit: cover)
    float bw = b.x - a.x, bh = b.y - a.y;
    float ta = (float)tex->width / (float)tex->height, ba = bw / bh;
    ImVec2 uv0(0, 0), uv1(1, 1);
    if (ta > ba) {
        float w = ba / ta;
        uv0.x = (1 - w) / 2;
        uv1.x = uv0.x + w;
    } else {
        float h = ta / ba;
        uv0.y = (1 - h) / 2;
        uv1.y = uv0.y + h;
    }
    dl->AddImageRounded(ImTextureRef(tex->id()), a, b, uv0, uv1, tint, rounding);
}

void circle_image(ImDrawList *dl, const TexturePtr &tex, ImVec2 c, float r, ImU32 tint) {
    if (!tex)
        return;
    dl->AddImageRounded(ImTextureRef(tex->id()), ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ImVec2(0, 0), ImVec2(1, 1), tint, r);
}

void focus_ring(ImDrawList *dl, ImVec2 a, ImVec2 b, float rounding, float t) {
    if (t <= 0.f)
        return;
    float pulse = 0.65f + 0.35f * (0.5f + 0.5f * (float)std::sin(now() * 4.0));
    float grow = S(4) * t;
    dl->AddRect(ImVec2(a.x - grow, a.y - grow), ImVec2(b.x + grow, b.y + grow), alpha(kCyan, t), rounding + grow, 0, S(4));
    dl->AddRect(ImVec2(a.x - grow - S(6), a.y - grow - S(6)), ImVec2(b.x + grow + S(6), b.y + grow + S(6)), alpha(kCyan, 0.25f * t * pulse), rounding + grow + S(6), 0, S(4));
}

void pill(ImDrawList *dl, ImVec2 pos, float size, const std::string &s, ImU32 bg, ImU32 fg) {
    ImVec2 ts = text_size(size, s);
    float px = S(12), py = S(4);
    dl->AddRectFilled(pos, ImVec2(pos.x + ts.x + px * 2, pos.y + ts.y + py * 2), bg, (ts.y + py * 2) * 0.5f);
    text(dl, size, ImVec2(pos.x + px, pos.y + py), fg, s);
}

void button_hint(ImDrawList *dl, ImVec2 &pos, const char *button, ImU32 button_color, const std::string &label) {
    float r = S(18);
    ImVec2 c(pos.x + r, pos.y + r);
    bool wide = strlen(button) > 1;
    if (wide) {
        ImVec2 bs = text_size(20, button);
        dl->AddRectFilled(ImVec2(pos.x, pos.y), ImVec2(pos.x + bs.x + S(20), pos.y + r * 2), IM_COL32(40, 48, 84, 255), r);
        text(dl, 20, ImVec2(pos.x + S(10), c.y - bs.y / 2), kText, button);
        pos.x += bs.x + S(20) + S(10);
    } else {
        dl->AddCircleFilled(c, r, button_color);
        text_centered(dl, 22, c, kDark, button);
        pos.x += r * 2 + S(10);
    }
    ImVec2 ls = text_size(22, label);
    text(dl, 22, ImVec2(pos.x, c.y - ls.y / 2), IM_COL32(198, 205, 235, 255), label);
    pos.x += ls.x + S(36);
}

} // namespace vexel::ui
