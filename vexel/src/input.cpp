#include "input.h"
#include "text_input.h"

using namespace winrt;
using namespace winrt::Windows::Gaming::Input;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::System;

namespace vexel::input {

static std::mutex g_mutex;
static bool g_key_down[BtnCount] = {};
static bool g_now[BtnCount] = {}, g_prev[BtnCount] = {};
static bool g_press[BtnCount] = {}, g_release[BtnCount] = {};
static float g_hold_time[BtnCount] = {};
static float g_repeat_time[BtnCount] = {};
static float g_lx = 0, g_ly = 0, g_rx = 0, g_ry = 0;
static Pointer g_pointer, g_pointer_pending;
static bool g_keyboard_last = false;
static bool g_consumed = false;
static std::vector<Gamepad> g_pads;
static float g_rumble_left = 0;

static void refresh_pads() {
    g_pads.clear();
    for (auto const &p : Gamepad::Gamepads())
        g_pads.push_back(p);
}

static int key_to_btn(VirtualKey k) {
    switch (k) {
    case VirtualKey::Up: case VirtualKey::W: case VirtualKey::GamepadDPadUp: return Up;
    case VirtualKey::Down: case VirtualKey::S: case VirtualKey::GamepadDPadDown: return Down;
    case VirtualKey::Left: case VirtualKey::A: case VirtualKey::GamepadDPadLeft: return Left;
    case VirtualKey::Right: case VirtualKey::D: case VirtualKey::GamepadDPadRight: return Right;
    case VirtualKey::Enter: case VirtualKey::Space: return A;
    case VirtualKey::Escape: case VirtualKey::Back: return B;
    case VirtualKey::F: return X;
    case VirtualKey::I: return Y;
    case VirtualKey::Q: return LB;
    case VirtualKey::E: return RB;
    case VirtualKey::Number1: return LT;
    case VirtualKey::Number3: return RT;
    case VirtualKey::Tab: return View;
    case VirtualKey::F1: return Menu;
    default: return -1;
    }
}

void init(CoreWindow const &window) {
    refresh_pads();
    Gamepad::GamepadAdded([](auto &&, auto &&) { std::lock_guard<std::mutex> l(g_mutex); refresh_pads(); });
    Gamepad::GamepadRemoved([](auto &&, auto &&) { std::lock_guard<std::mutex> l(g_mutex); refresh_pads(); });

    window.KeyDown([](CoreWindow const &, KeyEventArgs const &args) {
        auto k = args.VirtualKey();
        // Gamepad keys arrive as KeyDown on Xbox too; we read pads directly, so ignore them here
        if ((int)k >= (int)VirtualKey::GamepadA && (int)k <= (int)VirtualKey::GamepadRightThumbstickLeft) {
            args.Handled(true);
            return;
        }
        int b = key_to_btn(k);
        if (text_input::active()) {
            // Typing: only Enter and Escape act as buttons, the rest goes to the text box
            if (k == VirtualKey::Enter)
                b = A;
            else if (k == VirtualKey::Escape)
                b = B;
            else
                b = -1;
        }
        if (b >= 0) {
            std::lock_guard<std::mutex> l(g_mutex);
            g_key_down[b] = true;
            g_keyboard_last = true;
            args.Handled(true);
        }
    });
    window.KeyUp([](CoreWindow const &, KeyEventArgs const &args) {
        int b = key_to_btn(args.VirtualKey());
        if (b >= 0) {
            std::lock_guard<std::mutex> l(g_mutex);
            g_key_down[b] = false;
        }
        args.Handled(true);
    });
    window.PointerMoved([](CoreWindow const &, PointerEventArgs const &args) {
        auto pt = args.CurrentPoint();
        if (pt.PointerDevice().PointerDeviceType() != winrt::Windows::Devices::Input::PointerDeviceType::Mouse)
            return;
        auto pos = pt.Position();
        float dpi = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView().LogicalDpi() / 96.f;
        std::lock_guard<std::mutex> l(g_mutex);
        g_pointer_pending.x = pos.X * dpi;
        g_pointer_pending.y = pos.Y * dpi;
        g_pointer_pending.moved = true;
        g_keyboard_last = true;
    });
    window.PointerReleased([](CoreWindow const &, PointerEventArgs const &args) {
        auto pt = args.CurrentPoint();
        if (pt.PointerDevice().PointerDeviceType() != winrt::Windows::Devices::Input::PointerDeviceType::Mouse)
            return;
        auto kind = pt.Properties().PointerUpdateKind();
        std::lock_guard<std::mutex> l(g_mutex);
        if (kind == winrt::Windows::UI::Input::PointerUpdateKind::LeftButtonReleased)
            g_pointer_pending.clicked = true;
        if (kind == winrt::Windows::UI::Input::PointerUpdateKind::RightButtonReleased)
            g_pointer_pending.right_clicked = true;
    });
    window.PointerWheelChanged([](CoreWindow const &, PointerEventArgs const &args) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_pointer_pending.wheel += args.CurrentPoint().Properties().MouseWheelDelta() / 120.f;
    });
}

static float deadzone(double v, double dz = 0.24) {
    if (std::fabs(v) < dz)
        return 0.f;
    return (float)((v - (v > 0 ? dz : -dz)) / (1.0 - dz));
}

void update(float dt) {
    std::lock_guard<std::mutex> l(g_mutex);
    bool pad[BtnCount] = {};
    g_lx = g_ly = g_rx = g_ry = 0;
    for (auto &p : g_pads) {
        GamepadReading r = p.GetCurrentReading();
        auto b = r.Buttons;
        auto has = [&](GamepadButtons x) { return (b & x) == x; };
        pad[Up] |= has(GamepadButtons::DPadUp);
        pad[Down] |= has(GamepadButtons::DPadDown);
        pad[Left] |= has(GamepadButtons::DPadLeft);
        pad[Right] |= has(GamepadButtons::DPadRight);
        pad[A] |= has(GamepadButtons::A);
        pad[B] |= has(GamepadButtons::B);
        pad[X] |= has(GamepadButtons::X);
        pad[Y] |= has(GamepadButtons::Y);
        pad[LB] |= has(GamepadButtons::LeftShoulder);
        pad[RB] |= has(GamepadButtons::RightShoulder);
        pad[View] |= has(GamepadButtons::View);
        pad[Menu] |= has(GamepadButtons::Menu);
        pad[LS] |= has(GamepadButtons::LeftThumbstick);
        pad[RS] |= has(GamepadButtons::RightThumbstick);
        pad[LT] |= r.LeftTrigger > 0.5;
        pad[RT] |= r.RightTrigger > 0.5;
        float lx = deadzone(r.LeftThumbstickX), ly = deadzone(r.LeftThumbstickY);
        if (std::fabs(lx) > std::fabs(g_lx))
            g_lx = lx;
        if (std::fabs(ly) > std::fabs(g_ly))
            g_ly = ly;
        g_rx = deadzone(r.RightThumbstickX);
        g_ry = deadzone(r.RightThumbstickY);
        // Left stick also navigates menus
        pad[Up] |= ly > 0.55f;
        pad[Down] |= ly < -0.55f;
        pad[Left] |= lx < -0.55f;
        pad[Right] |= lx > 0.55f;
        bool any = false;
        for (bool v : pad)
            any |= v;
        if (any)
            g_keyboard_last = false;

        if (g_rumble_left > 0) {
            g_rumble_left -= dt;
            GamepadVibration v{};
            if (g_rumble_left > 0)
                v.LeftMotor = v.RightMotor = 0.35;
            p.Vibration(v);
        }
    }

    for (int i = 0; i < BtnCount; ++i) {
        g_prev[i] = g_now[i];
        g_now[i] = pad[i] || g_key_down[i];
        g_press[i] = g_now[i] && !g_prev[i];
        g_release[i] = !g_now[i] && g_prev[i];
        if (g_now[i]) {
            g_hold_time[i] += dt;
        } else {
            g_hold_time[i] = 0;
            g_repeat_time[i] = 0;
        }
        // Auto-repeat for directions and bumpers: first after 0.35s, then every 0.07s
        if (g_now[i] && !g_press[i] && (i <= Right) && g_hold_time[i] > 0.35f) {
            g_repeat_time[i] += dt;
            if (g_repeat_time[i] >= 0.07f) {
                g_repeat_time[i] = 0;
                g_press[i] = true;
            }
        }
    }

    g_pointer.x = g_pointer_pending.x;
    g_pointer.y = g_pointer_pending.y;
    g_pointer.moved = g_pointer_pending.moved;
    g_pointer.clicked = g_pointer_pending.clicked;
    g_pointer.right_clicked = g_pointer_pending.right_clicked;
    g_pointer.wheel = g_pointer_pending.wheel;
    if (g_pointer.moved || g_pointer.clicked)
        g_pointer.active = true;
    if (!g_keyboard_last)
        g_pointer.active = false;
    g_pointer_pending.moved = g_pointer_pending.clicked = g_pointer_pending.right_clicked = false;
    g_pointer_pending.wheel = 0;
    g_consumed = false;
}

bool pressed(Btn b) { return !g_consumed && g_press[b]; }
bool held(Btn b) { return g_now[b]; }
bool released(Btn b) { return !g_consumed && g_release[b]; }
float stick_lx() { return g_lx; }
float stick_ly() { return g_ly; }
float stick_rx() { return g_rx; }
float stick_ry() { return g_ry; }
const Pointer &pointer() { return g_pointer; }
bool any_gamepad() { return !g_pads.empty(); }
bool last_was_keyboard() { return g_keyboard_last; }
void consume() { g_consumed = true; }
void rumble(float, float seconds) { g_rumble_left = seconds; }

PadState pad_state(int index) {
    PadState s;
    std::lock_guard<std::mutex> l(g_mutex);
    if (index < 0 || index >= (int)g_pads.size())
        return s;
    for (int i = 0; i < BtnCount; ++i)
        if (g_now[i])
            s.buttons |= 1u << i;
    GamepadReading r = g_pads[index].GetCurrentReading();
    s.lx = (float)r.LeftThumbstickX;
    s.ly = (float)r.LeftThumbstickY;
    s.rx = (float)r.RightThumbstickX;
    s.ry = (float)r.RightThumbstickY;
    s.lt = (float)r.LeftTrigger;
    s.rt = (float)r.RightTrigger;
    return s;
}

} // namespace vexel::input
