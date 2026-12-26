#pragma once
#include <string>

#include "images.h"

namespace mathtex {
void start();
void stop();
// nullptr while it is being rendered
const Tex* get(const std::string& tex, bool display, float font_px, unsigned rgba);
// once per frame, on the GL thread
bool upload_pending();
bool busy();
}  // namespace mathtex
