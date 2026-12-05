#pragma once

// A model a Lens's script builds (MLComponent.build): the camera picture cut to a face's square
// goes in beside the numbers the script gives, and what comes out is shown as pictures or read
// by the script as numbers. See "Models scripts build" in native/lens-engine.md.

#include "baldhead.h"

namespace scriptmodel {

// `square` of `camera` (RGB888) as the model's picture input: its values 0 to 255, between the
// frame's pixels; past the frame's edge, the edge.
inline dnn::Tensor cut(const QImage &camera, const baldhead::Square &square, int channels, int rows, int columns)
{
    dnn::Tensor in;
    in.shape(channels, rows, columns);
    const int width = camera.width(), height = camera.height();
    const double cosine = std::cos(square.turn), sine = std::sin(square.turn);
    const auto pixel = [&](int x, int y) { return camera.constScanLine(std::clamp(y, 0, height - 1)) + 3 * std::clamp(x, 0, width - 1); };
    for (int row = 0; row < rows; ++row)
        for (int column = 0; column < columns; ++column) {
            const double u = (column + 0.5) / columns - 0.5, v = (row + 0.5) / rows - 0.5;
            const double atX = square.centre.x() + (u * cosine - v * sine) * square.side - 0.5;
            const double atY = square.centre.y() + (u * sine + v * cosine) * square.side - 0.5;
            const int x = int(std::floor(atX)), y = int(std::floor(atY));
            const float fx = float(atX - x), fy = float(atY - y);
            const uchar *a = pixel(x, y), *b = pixel(x + 1, y), *c = pixel(x, y + 1), *d = pixel(x + 1, y + 1);
            for (int channel = 0; channel < std::min(channels, 3); ++channel)
                in.plane(channel)[size_t(row) * columns + column] =
                    (a[channel] * (1 - fx) + b[channel] * fx) * (1 - fy) + (c[channel] * (1 - fx) + d[channel] * fx) * fy;
        }
    return in;
}

// What a model gave, as the picture a material reads: each value over 255, kept within 0 to 1.
// Four planes are red, green, blue and alpha; two are red and green; one is grey.
inline QImage picture(const dnn::Tensor &made)
{
    if (made.channels < 1 || made.height < 1 || made.width < 1)
        return {};
    QImage out(made.width, made.height, QImage::Format_RGBA8888);
    const size_t count = size_t(made.height) * made.width;
    const auto byte = [](float value) { return uchar(std::lround(std::clamp(value, 0.0f, 255.0f))); };
    for (int y = 0; y < made.height; ++y) {
        uchar *line = out.scanLine(y);
        for (int x = 0; x < made.width; ++x) {
            const size_t at = size_t(y) * made.width + x;
            const float *values = made.values.data() + at;
            const uchar first = byte(values[0]);
            line[4 * x] = first;
            line[4 * x + 1] = made.channels >= 2 ? byte(values[count]) : first;
            line[4 * x + 2] = made.channels >= 3 ? byte(values[2 * count]) : made.channels == 1 ? first : 0;
            line[4 * x + 3] = made.channels >= 4 ? byte(values[3 * count]) : 255;
        }
    }
    return out;
}

} // namespace scriptmodel
