#pragma once
#include "pch.h"

namespace vexel::ftp {
bool start(uint16_t port = 2121);
void stop();
bool running();
std::string address(); // ftp://ip:port
} // namespace vexel::ftp
