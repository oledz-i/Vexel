// Vexel - PS Vita emulation for Xbox (UWP / Dev Mode)
#include "pch.h"

#include "art.h"
#include "audio.h"
#include "fsutil.h"
#include "emu.h"
#include "ftp.h"
#include "gpu.h"
#include "input.h"
#include "settings.h"
#include "shell.h"
#include "ui.h"

using namespace winrt;
using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::ApplicationModel::Activation;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::UI::ViewManagement;

namespace {

struct App : implements<App, IFrameworkViewSource, IFrameworkView> {
    CoreWindow window_{nullptr};
    bool visible_ = true;
    bool closed_ = false;
    bool resized_ = false;

    IFrameworkView CreateView() { return *this; }

    void Initialize(CoreApplicationView const &view) {
        view.Activated({this, &App::OnActivated});
        CoreApplication::Suspending({this, &App::OnSuspending});
        CoreApplication::Resuming({this, &App::OnResuming});
    }

    void Load(hstring const &) {}
    void Uninitialize() {}

    void SetWindow(CoreWindow const &window) {
        window_ = window;
        window.VisibilityChanged([this](auto &&, VisibilityChangedEventArgs const &args) { visible_ = args.Visible(); });
        window.Closed([this](auto &&, auto &&) { closed_ = true; });
        window.SizeChanged([this](auto &&, auto &&) { resized_ = true; });
        // Keep the B button from sending the app to the background on Xbox
        try {
            winrt::Windows::UI::Core::SystemNavigationManager::GetForCurrentView().BackRequested([](auto &&, BackRequestedEventArgs const &args) { args.Handled(true); });
        } catch (...) {
        }
        // Use the whole TV, not the "safe" area, and keep the mouse cursor mode off
        try {
            ApplicationView::GetForCurrentView().SetDesiredBoundsMode(ApplicationViewBoundsMode::UseCoreWindow);
        } catch (...) {
        }
    }

    void OnActivated(CoreApplicationView const &, IActivatedEventArgs const &) {
        CoreWindow::GetForCurrentThread().Activate();
    }

    void OnSuspending(IInspectable const &, SuspendingEventArgs const &args) {
        auto deferral = args.SuspendingOperation().GetDeferral();
        vexel::settings().save();
        vexel::gpu().wait_idle();
        deferral.Complete();
    }

    void OnResuming(IInspectable const &, IInspectable const &) {}

    // Last words for a crash: what and where, so a log grabbed over FTP says why it died
    static LONG WINAPI on_crash(EXCEPTION_POINTERS *ep) {
        auto *rec = ep->ExceptionRecord;
        HMODULE mod = nullptr;
        wchar_t name[MAX_PATH] = L"?";
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)rec->ExceptionAddress, &mod);
        if (mod)
            GetModuleFileNameW(mod, name, MAX_PATH);
        const wchar_t *base = wcsrchr(name, L'\\');
        vexel::log("CRASH: exception 0x%08X at %p (%ls+0x%llX)%s%s 0x%llX", (unsigned)rec->ExceptionCode, rec->ExceptionAddress,
            base ? base + 1 : name, (unsigned long long)((uintptr_t)rec->ExceptionAddress - (uintptr_t)mod),
            rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ? (rec->ExceptionInformation[0] == 1 ? ", writing" : rec->ExceptionInformation[0] == 8 ? ", executing" : ", reading") : "",
            rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ? " address" : "",
            rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ? (unsigned long long)rec->ExceptionInformation[1] : 0ull);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void Run() {
        using namespace vexel;
        SetUnhandledExceptionFilter(&on_crash);
        std::set_terminate([] {
            vexel::log("CRASH: std::terminate (an uncaught C++ exception)");
            std::abort();
        });
        init_paths_and_settings();
        log("Vexel %s starting", VEXEL_VERSION);

        // Safe mode: if the last launch died before it got going, skip the heavy parts
        // this time (core, music, art) so the app always opens and logs can be fetched
        const std::wstring marker = fsx::join(fsx::local_dir(), L"starting.flag");
        const bool safe_mode = fsx::exists(marker);
        fsx::write_file(marker, "1", 1);
        if (safe_mode)
            log("Safe mode: the last launch didn't finish starting, core/music/art are off for this run");

        auto stage = [&](const char *name, auto &&fn) {
            log("Init: %s", name);
            try {
                fn();
            } catch (const winrt::hresult_error &e) {
                log("Init: %s failed (0x%08X %ls)", name, (unsigned)e.code(), e.message().c_str());
            } catch (const std::exception &e) {
                log("Init: %s failed (%s)", name, e.what());
            } catch (...) {
                log("Init: %s failed", name);
            }
        };

        bool gpu_ok = false;
        stage("Direct3D 12", [&] { gpu_ok = gpu().init(window_); });
        if (!gpu_ok) {
            log("Direct3D 12 could not start");
            DeleteFileFromAppW(marker.c_str());
            return;
        }
#ifdef VEXEL_DEV_BUILD
        // FTP first, so logs can be grabbed even if something later goes wrong
        stage("FTP", [&] {
            if (settings().get_bool("dev.ftp", true))
                ftp::start(2121);
        });
#endif
        stage("input", [&] { input::init(window_); });
        stage("ui", [&] { ui::init(1.f); });
        if (!safe_mode) {
            stage("audio", [&] { audio::init(); });
            stage("art", [&] { art::init(); });
        }
        emu::set_safe_mode(safe_mode);
        stage("shell", [&] { shell::init(); });
        if (safe_mode)
            shell::message("Safe mode", "Vexel didn't finish starting last time, so the emulator core, music and art downloads are off for this run. Restart Vexel to try normally again. The log is vexel.log.");
        log("GPU %s, output %ux%u", gpu().adapter_name().c_str(), gpu().width(), gpu().height());

        auto last = std::chrono::steady_clock::now();
        double trim_timer = 0;
        double alive = 0;
        bool marker_cleared = false;
        while (!closed_) {
            window_.Dispatcher().ProcessEvents(visible_ ? CoreProcessEventsOption::ProcessAllIfPresent : CoreProcessEventsOption::ProcessOneAndAllPending);
            if (!visible_)
                continue;
            auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - last).count();
            last = now;
            dt = std::clamp(dt, 0.f, 0.1f);
            alive += dt;
            if (!marker_cleared && alive > 8.0) {
                marker_cleared = true;
                DeleteFileFromAppW(marker.c_str());
                log("Started fine");
            }

            if (resized_) {
                resized_ = false;
                auto b = window_.Bounds();
                float dpi = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView().LogicalDpi() / 96.f;
                gpu().resize((uint32_t)std::lround(b.Width * dpi), (uint32_t)std::lround(b.Height * dpi));
            }

            input::update(dt);

            // A game owns the screen (its Vulkan swapchain): just feed it input
            if (emu::running()) {
                emu::game_tick(dt);
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
                continue;
            }

            ui::new_frame(dt, gpu().width(), gpu().height());
            shell::frame(dt);
            const float clear[4] = {0.027f, 0.035f, 0.07f, 1.f};
            if (auto *list = gpu().begin_frame(clear)) {
                ui::render(list);
                gpu().end_frame(true);
            } else {
                ImGui::EndFrame(); // a game took the screen this frame
            }

            trim_timer += dt;
            if (trim_timer > 30.0) {
                trim_timer = 0;
                ui::image_cache_trim();
            }
        }
        emu::stop();
        settings().save();
#ifdef VEXEL_DEV_BUILD
        ftp::stop();
#endif
        art::shutdown();
        audio::shutdown();
        gpu().wait_idle();
        ui::shutdown();
        gpu().shutdown();
    }
};

} // namespace

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    init_apartment(apartment_type::single_threaded);
    CoreApplication::Run(make<App>());
    return 0;
}
