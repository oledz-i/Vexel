#pragma once
#include "pch.h"

namespace vexel::input {

enum Btn {
    Up, Down, Left, Right,
    A, B, X, Y,
    LB, RB, LT, RT,
    View, Menu, LS, RS,
    BtnCount
};

struct Pointer {
    float x = 0, y = 0;
    bool moved = false;      // moved this frame
    bool clicked = false;    // left click released this frame
    bool right_clicked = false;
    float wheel = 0;         // notches this frame
    bool active = false;     // mouse used recently (show hover)
};

void init(winrt::Windows::UI::Core::CoreWindow const &window);
void update(float dt);

bool pressed(Btn b);   // edge (directions auto-repeat while held)
bool held(Btn b);
bool released(Btn b);
float stick_lx();
float stick_ly();
float stick_rx();
float stick_ry();
const Pointer &pointer();
bool any_gamepad();
bool last_was_keyboard();
void consume(); // swallow all presses this frame
void rumble(float strength, float seconds);

// Raw gamepad state for the emulator side
struct PadState {
    uint32_t buttons = 0; // bit per Btn
    float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
};
PadState pad_state(int index);

} // namespace vexel::input
