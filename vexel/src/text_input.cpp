#include "text_input.h"

using namespace winrt;
using namespace winrt::Windows::UI::Text::Core;
using namespace winrt::Windows::UI::ViewManagement::Core;

namespace vexel::text_input {

static std::mutex g_mutex;
static bool g_active = false;
static std::string g_title;
static std::wstring g_text;
static std::function<void(bool, const std::string &)> g_done;
static CoreTextEditContext g_ctx{nullptr};
static CoreTextRange g_sel{0, 0};

static void ensure_context() {
    if (g_ctx)
        return;
    g_ctx = CoreTextServicesManager::GetForCurrentView().CreateEditContext();
    g_ctx.InputScope(CoreTextInputScope::Text);
    g_ctx.TextRequested([](CoreTextEditContext const &, CoreTextTextRequestedEventArgs const &args) {
        std::lock_guard<std::mutex> l(g_mutex);
        auto req = args.Request();
        auto r = req.Range();
        int32_t start = std::clamp(r.StartCaretPosition, 0, (int32_t)g_text.size());
        int32_t end = std::clamp(r.EndCaretPosition, start, (int32_t)g_text.size());
        req.Text(hstring(g_text.substr(start, end - start)));
    });
    g_ctx.SelectionRequested([](CoreTextEditContext const &, CoreTextSelectionRequestedEventArgs const &args) {
        std::lock_guard<std::mutex> l(g_mutex);
        args.Request().Selection(g_sel);
    });
    g_ctx.TextUpdating([](CoreTextEditContext const &, CoreTextTextUpdatingEventArgs const &args) {
        std::lock_guard<std::mutex> l(g_mutex);
        auto r = args.Range();
        int32_t start = std::clamp(r.StartCaretPosition, 0, (int32_t)g_text.size());
        int32_t end = std::clamp(r.EndCaretPosition, start, (int32_t)g_text.size());
        std::wstring ins(args.Text());
        g_text.replace(start, end - start, ins);
        g_sel = args.NewSelection();
    });
    g_ctx.SelectionUpdating([](CoreTextEditContext const &, CoreTextSelectionUpdatingEventArgs const &args) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_sel = args.Selection();
    });
    g_ctx.FormatUpdating([](CoreTextEditContext const &, CoreTextFormatUpdatingEventArgs const &) {});
    g_ctx.LayoutRequested([](CoreTextEditContext const &, CoreTextLayoutRequestedEventArgs const &) {});
}

void begin(const std::string &title, const std::string &initial, std::function<void(bool, const std::string &)> done) {
    ensure_context();
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_title = title;
        int n = MultiByteToWideChar(CP_UTF8, 0, initial.c_str(), (int)initial.size(), nullptr, 0);
        g_text.assign(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, initial.c_str(), (int)initial.size(), g_text.data(), n);
        g_sel = {(int32_t)g_text.size(), (int32_t)g_text.size()};
        g_done = std::move(done);
        g_active = true;
    }
    g_ctx.NotifyFocusEnter();
    g_ctx.NotifyTextChanged({0, 0}, (int32_t)g_text.size(), g_sel);
    try {
        CoreInputView::GetForCurrentView().TryShow(CoreInputViewKind::Keyboard);
    } catch (...) {
    }
}

bool active() { return g_active; }
const std::string &title() { return g_title; }

std::string text() {
    std::lock_guard<std::mutex> l(g_mutex);
    return narrow(g_text);
}

void backspace() {
    std::lock_guard<std::mutex> l(g_mutex);
    if (!g_text.empty())
        g_text.pop_back();
    g_sel = {(int32_t)g_text.size(), (int32_t)g_text.size()};
}

void finish(bool ok) {
    std::function<void(bool, const std::string &)> cb;
    std::string result;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        if (!g_active)
            return;
        g_active = false;
        cb = std::move(g_done);
        result = narrow(g_text);
    }
    if (g_ctx)
        g_ctx.NotifyFocusLeave();
    try {
        CoreInputView::GetForCurrentView().TryHide();
    } catch (...) {
    }
    if (cb)
        cb(ok, result);
}

} // namespace vexel::text_input
