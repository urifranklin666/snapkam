#include "retouch.h"
#include "renderrows.h"

#include <QImage>
#include <algorithm>
#include <cmath>

namespace {
QImage blur(const QImage &source, bool horizontal)
{
    // Expand linear sampling at offsets 1.444444 and 3.357143 into integer taps.
    constexpr int weights[] = {5, 9, 12, 15, 18, 15, 12, 9, 5};
    QImage result(source.size(), QImage::Format_RGBA8888);
    if (result.isNull())
        return {};
    for (int y = 0; y < source.height(); ++y) {
        auto *target = result.scanLine(y);
        for (int x = 0; x < source.width(); ++x, target += 4) {
            int sum[3]{};
            for (int tap = -4; tap <= 4; ++tap) {
                const int sx = horizontal ? std::clamp(x + tap, 0, source.width() - 1) : x;
                const int sy = horizontal ? y : std::clamp(y + tap, 0, source.height() - 1);
                const auto *sample = source.constScanLine(sy) + sx * 4;
                for (int channel = 0; channel < 3; ++channel)
                    sum[channel] += sample[channel] * weights[tap + 4];
            }
            for (int channel = 0; channel < 3; ++channel)
                target[channel] = (sum[channel] + 50) / 100;
            target[3] = 255;
        }
    }
    return result;
}
}

void applyRetouch(QImage &frame, float intensity, QSize blurSize)
{
    if (frame.isNull() || frame.format() != QImage::Format_RGBA8888 || !(intensity > 0))
        return;
    intensity = std::min(intensity, 1.0f);
    const QSize reduced = blurSize.isEmpty() ? QSize(std::max(1, frame.width() / 4),
                                                     std::max(1, frame.height() / 4)) : blurSize;
    const QImage input = frame.convertToFormat(QImage::Format_RGBX8888)
        .scaled(reduced, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QImage smoothed = blur(blur(input, true), false)
        .scaled(frame.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (smoothed.isNull())
        return;

    auto *pixels = frame.bits();
    const int rowStride = frame.bytesPerLine();
    const int width = frame.width();
    renderRows(frame.height(), [&](int first, int end) {
        for (int y = first; y < end; ++y) {
            auto *pixel = pixels + y*rowStride;
            const auto *sample = smoothed.constScanLine(y);
            for (int x = 0; x < width; ++x, pixel += 4, sample += 4) {
                const float originalLength = std::sqrt(pixel[1] * pixel[1] + pixel[2] * pixel[2]);
                const float blurredLength = std::sqrt(sample[1] * sample[1] + sample[2] * sample[2]);
                const float value = std::clamp((originalLength - blurredLength) / 255.0f + 0.5f, 0.0f, 1.0f);
                float power = std::min(value, 1.0f - value);
                power *= power;
                power *= power;
                power = power * power * 128.0f;
                const float curveWeight = value >= 0.5f ? power : 1.0f - power;

                int differenceSquared = 0;
                for (int channel = 0; channel < 3; ++channel) {
                    const int difference = sample[channel] - pixel[channel];
                    differenceSquared += difference * difference;
                }
                constexpr float thresholdSquared = (0.1f * 255) * (0.1f * 255);
                const float detailWeight = differenceSquared >= thresholdSquared ? 0.05f : 0.0f;
                for (int channel = 0; channel < 3; ++channel) {
                    const float original = pixel[channel] / 255.0f;
                    const float curve = std::clamp(-0.391731f * original * original +
                                                    1.4554f * original - 0.0637f, 0.0f, 1.0f);
                    const float target = pixel[channel] + curveWeight * (curve * 255.0f - pixel[channel]) +
                                         detailWeight * (sample[channel] - pixel[channel]);
                    pixel[channel] = std::lround(std::clamp(pixel[channel] +
                        intensity * (target - pixel[channel]), 0.0f, 255.0f));
                }
            }
        }
    });
}
