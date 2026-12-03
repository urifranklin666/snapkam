#pragma once

// A "Face Texture" (Provider.FaceTextureProvider): the camera picture cut to a
// face, for a material to draw somewhere else (Lens 57858980921 wraps it
// round an egg).
//
// The scene gives the face's index, a region (0, the whole face, is the only
// one met), a scale and an offset. **Fitted, not read from the client:**
// which rectangle "the whole face" is. Here it is a rectangle turned with the
// eye line, as wide as the jaw points and from above the brows to the chin,
// with the margins below, chosen against the one captured original
// (57858980921: half a box to each side, 1.1 above, 0.4 below scores 10.46;
// 0.4 or 0.7 to the sides 10.9, 0.9 or 1.2 above 11.0 and 11.9). The cut is
// so about twice the face's width and two and a half times its height, and
// takes in the hair and the neck.

#include <QImage>
#include <QList>
#include <QPointF>
#include <algorithm>
#include <cmath>

namespace facetexture {

struct Settings {
    int faceIndex = 0;
    int region = 0;
    double scaleX = 1, scaleY = 1, offsetX = 0, offsetY = 0;
    // Margins, in parts of the points' own box: to each side, above the brows, below the chin.
    double side = 0.5, above = 1.1, below = 0.4;
    int size = 512;
};

// The cut for a face given as the 68 points, from an RGB camera picture. Null without a face.
inline QImage cut(const QImage &camera, const QList<QPointF> &points, const Settings &settings)
{
    if (points.size() < 68 || camera.isNull())
        return {};
    QPointF left, right;
    for (int i = 36; i <= 41; ++i)
        left += points[i] / 6;
    for (int i = 42; i <= 47; ++i)
        right += points[i] / 6;
    const double turn = std::atan2(right.y() - left.y(), right.x() - left.x());
    const double cosine = std::cos(turn), sine = std::sin(turn);
    // The points' box in the face's own directions (x along the eye line, y down the face).
    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
    for (int i = 0; i < 68; ++i) {
        const double x = points[i].x() * cosine + points[i].y() * sine, y = -points[i].x() * sine + points[i].y() * cosine;
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
    const double wide = x1 - x0, high = y1 - y0;
    if (!(wide > 2 && high > 2))
        return {};
    x0 -= wide * settings.side, x1 += wide * settings.side, y0 -= high * settings.above, y1 += high * settings.below;
    // The provider's scale and offset: about the box's middle, the offset in half boxes (y up).
    const double midX = (x0 + x1) / 2 + settings.offsetX * (x1 - x0) / 2, midY = (y0 + y1) / 2 - settings.offsetY * (y1 - y0) / 2;
    const double halfX = (x1 - x0) / 2 / std::max(settings.scaleX, 1e-3), halfY = (y1 - y0) / 2 / std::max(settings.scaleY, 1e-3);
    const QImage source = camera.convertToFormat(QImage::Format_RGB888);
    const int width = source.width(), height = source.height(), size = std::clamp(settings.size, 16, 2048);
    QImage out(size, size, QImage::Format_RGB888);
    const auto pixel = [&](int x, int y) { return source.constScanLine(std::clamp(y, 0, height - 1)) + 3 * std::clamp(x, 0, width - 1); };
    for (int row = 0; row < size; ++row) {
        uchar *line = out.scanLine(row);
        for (int column = 0; column < size; ++column) {
            const double fx = midX + ((column + 0.5) / size * 2 - 1) * halfX, fy = midY + ((row + 0.5) / size * 2 - 1) * halfY;
            const double atX = fx * cosine - fy * sine - 0.5, atY = fx * sine + fy * cosine - 0.5;
            const int x = int(std::floor(atX)), y = int(std::floor(atY));
            const double u = atX - x, v = atY - y;
            const uchar *a = pixel(x, y), *b = pixel(x + 1, y), *c = pixel(x, y + 1), *d = pixel(x + 1, y + 1);
            for (int channel = 0; channel < 3; ++channel)
                line[3 * column + channel] =
                    uchar(std::lround((a[channel] * (1 - u) + b[channel] * u) * (1 - v) + (c[channel] * (1 - u) + d[channel] * u) * v));
        }
    }
    return out;
}

} // namespace facetexture
