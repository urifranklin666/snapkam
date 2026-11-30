#include "lensframe.h"
#include "renderrows.h"
#include <QPainter>
#include <algorithm>
#include <cmath>

QImage prepareCameraFrame(const QImage &source, QSize size, bool cropToFill)
{
    QImage frame(size, QImage::Format_RGBA8888);
    frame.fill(Qt::black);
    const auto mode = cropToFill ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
    const QImage scaled = source.scaled(size, mode, Qt::SmoothTransformation);
    QPainter painter(&frame);
    painter.drawImage((size.width() - scaled.width()) / 2,
                      (size.height() - scaled.height()) / 2, scaled);
    return frame;
}

QImage vignetteGain(const QImage &texture, double opacity)
{
    // UV scale (2,2), offset (0,1), mirrored repeat and lower-left texture origin.
    QImage gains(texture.size() * 2, QImage::Format_Grayscale8);
    for (int y = 0; y < gains.height(); ++y) {
        auto *row = gains.scanLine(y);
        const int sy = std::min(y, gains.height() - 1 - y);
        for (int x = 0; x < gains.width(); ++x) {
            const int sx = std::min(x, gains.width() - 1 - x);
            row[x] = std::lround(255 + opacity * (qRed(texture.pixel(sx, sy)) - 255));
        }
    }
    return gains;
}

void applyVignette(QImage &frame, const QImage &gain)
{
    if (gain.isNull() || gain.format() != QImage::Format_Grayscale8 ||
        frame.size() != gain.size() || frame.format() != QImage::Format_RGBA8888)
        return;
    for (int y = 0; y < frame.height(); ++y) {
        auto *pixel = frame.scanLine(y);
        const auto *row = gain.constScanLine(y);
        for (int x = 0; x < frame.width(); ++x, pixel += 4)
            for (int channel = 0; channel < 3; ++channel)
                pixel[channel] = (pixel[channel] * row[x] + 127) / 255;
    }
}

void applyVideoPass(QImage &frame, const VideoPass &pass)
{
    if (frame.isNull() || frame.format() != QImage::Format_RGBA8888)
        return;
    const QImage source = frame;
    auto *output = frame.bits();
    const int width = frame.width(), height = frame.height(), stride = frame.bytesPerLine();
    const auto channel = [width](const uchar *row, float x, int c) {
        const float position = std::clamp(x, 0.f, float(width - 1));
        const int left = int(position), right = std::min(left + 1, width - 1);
        return row[4 * left + c] + (position - left) * (row[4 * right + c] - row[4 * left + c]);
    };
    const auto sample = [&](float x, float y, int c) {
        const float position = std::clamp(y, 0.f, float(height - 1));
        const int top = int(position), bottom = std::min(top + 1, height - 1);
        const float a = channel(source.constScanLine(top), x, c);
        const float b = channel(source.constScanLine(bottom), x, c);
        return a + (position - top) * (b - a);
    };
    renderRows(height, [&](int first, int end) {
        for (int y = first; y < end; ++y) {
            const float v = (y + .5f) / height;
            const auto *in = source.constScanLine(y);
            auto *out = output + y * stride;
            for (int x = 0; x < width; ++x, in += 4, out += 4) {
                if (pass.kind == VideoPass::Kind::AnalogTv) {
                    const float u = (x + .5f) / width;
                    const float edge = 1.f - .0025f - u * (1.f - u) * v * (1.f - v);
                    const float offset = .004f * pass.amount * std::pow(edge, 15.f);
                    out[0] = std::lround(sample(x + offset * width, y - offset * height, 0));
                    out[1] = std::lround(sample(x - offset * width, y + offset * height, 1));
                } else {
                    // With zero screen offset, all three VHS taps read this pixel.
                    const float luma = .299f * in[0] + .587f * in[1] + .114f * in[2];
                    const float u = (in[2] - luma) * (.436f / .886f) * (1.f + pass.amount);
                    const float v = (in[0] - luma) * (.615f / .701f) * (1.f + pass.amount);
                    out[0] = std::lround(std::clamp(luma + 1.14f * v, 0.f, 255.f));
                    out[1] = std::lround(std::clamp(luma - .395f * u - .581f * v, 0.f, 255.f));
                    out[2] = std::lround(std::clamp(luma + 2.033f * u, 0.f, 255.f));
                }
            }
        }
    });
}
