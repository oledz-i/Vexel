#pragma once
#include "pch.h"

namespace vexel {

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;
    bool valid() const { return width > 0 && height > 0 && !rgba.empty(); }
};

// Decode PNG/JPEG/GIF/BMP/WebP (whatever WIC supports). max_dim > 0 downscales.
bool decode_image(const uint8_t *data, size_t size, Image &out, int max_dim = 0);
bool load_image_file(const std::wstring &path, Image &out, int max_dim = 0);
bool save_png(const std::wstring &path, const Image &img);

} // namespace vexel
