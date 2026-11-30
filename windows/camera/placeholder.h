#pragma once

#include <cstdint>

namespace snapkam {

// What the camera offers when an app opens it before SnapKam sends anything:
// SnapKam's own output size and rate, so the stream need not change later.
constexpr int placeholderWidth = 1280;
constexpr int placeholderHeight = 720;
constexpr float placeholderFramerate = 30.0f;

// Draws the picture shown while SnapKam is not sending into `dib`, a bottom-up
// 24-bit DIB of width x height with rows padded to four bytes: the interface's
// dark background (#0e1012) and "Start the virtual camera in SnapKam" in the
// middle. Without GDI the background alone is drawn.
void drawPlaceholder(uint8_t *dib, int width, int height);

} // namespace snapkam
