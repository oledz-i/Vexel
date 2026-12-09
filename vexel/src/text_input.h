#pragma once
#include "pch.h"

namespace vexel::text_input {

// Opens the system on-screen keyboard (Xbox) / takes physical keyboard input.
// The shell draws the edit box; call finish() to confirm or cancel.
void begin(const std::string &title, const std::string &initial, std::function<void(bool ok, const std::string &text)> done);
bool active();
const std::string &title();
std::string text();
void finish(bool ok);
void backspace();

} // namespace vexel::text_input
