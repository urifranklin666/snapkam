#include "colorlut.h"
#include "renderrows.h"
#include "lensarchive.h"

#include <QBuffer>
#include <QImageReader>
#include <algorithm>
#include <cmath>

namespace {
constexpr int levels = 16;

float interpolate(float lower, float upper, float fraction)
{
    return lower + (upper - lower) * fraction;
}
}

bool ColorLut::load(const QString &path)
{
    QImageReader reader(path, "png");
    return loadTexture(reader);
}

bool ColorLut::loadArchive(const QString &path, QString &error, LensSettings *effects)
{
    LensSettings settings;
    auto png = archivedLookupPng(path, error, &settings);
    if (png.isEmpty())
        return false;
    if (loadArchivedTexture(std::move(png))) {
        if (effects)
            *effects = settings;
        return true;
    }
    error = QStringLiteral("Could not decode the archived Lens lookup texture.");
    return false;
}

bool ColorLut::loadArchivedTexture(QByteArray png)
{
    QBuffer buffer(&png);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "png");
    const QSize size = reader.size();
    const int scale = size.height() / levels;
    if (scale > 1 && scale <= 8 && size == QSize(levels * levels * scale, levels * scale)) {
        const auto expanded = reader.read();
        if (expanded.isNull())
            return false;
        QImage compact(levels * levels, levels, QImage::Format_RGBA8888);
        // The shader addresses a 256×16 grid in normalized texture coordinates.
        for (int y = 0; y < compact.height(); ++y)
            for (int x = 0; x < compact.width(); ++x)
                compact.setPixelColor(x, y, expanded.pixelColor(x * scale + scale / 2, y * scale + scale / 2));
        compact.flip(Qt::Vertical);
        return setTexture(compact);
    }
    if (loadTexture(reader)) {
        // Archived Lens textures use the lower-left origin observed in the reference render.
        texture.flip(Qt::Vertical);
        return true;
    }
    return false;
}

bool ColorLut::loadMask(const QString &path, QSize frameSize)
{
    QImageReader reader(path, "png");
    const auto size = reader.size();
    if (!size.isValid() || size.width() > 4096 || size.height() > 4096 || !frameSize.isValid())
        return false;
    QImage image = reader.read();
    if (image.isNull())
        return false;

    // The shader uses the red channel, independent of green, blue, and alpha.
    image = image.convertToFormat(QImage::Format_RGBA8888);
    QImage red(size, QImage::Format_Grayscale8);
    if (image.isNull() || red.isNull())
        return false;
    for (int y = 0; y < size.height(); ++y) {
        const auto *source = image.constScanLine(y);
        auto *target = red.scanLine(y);
        for (int x = 0; x < size.width(); ++x)
            target[x] = source[x * 4];
    }
    mask = red.scaled(frameSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return !mask.isNull();
}

bool ColorLut::loadTexture(QImageReader &reader)
{
    if (reader.size() != QSize(levels * levels, levels))
        return false;
    return setTexture(reader.read());
}

bool ColorLut::setTexture(const QImage &image)
{
    if (image.isNull())
        return false;
    texture = image.convertToFormat(QImage::Format_RGBA8888);
    for (int value = 0; value < 256; ++value) {
        const float position = value * (levels - 1) / 255.0f;
        const int lower = static_cast<int>(position);
        axis[value] = {lower, std::min(lower + 1, levels - 1), position - lower};
    }
    return available();
}

void ColorLut::apply(QImage &rgba, float intensity) const
{
    if (!available() || rgba.format() != QImage::Format_RGBA8888 || intensity <= 0)
        return;
    intensity = std::min(intensity, 1.0f);
    if (!mask.isNull() && mask.size() != rgba.size())
        return;
    const auto *table = texture.constBits();
    const int stride = texture.bytesPerLine();

    auto *pixels = rgba.bits();
    const int rowStride = rgba.bytesPerLine();
    const int width = rgba.width();
    renderRows(rgba.height(), [&](int first, int end) {
        for (int y = first; y < end; ++y) {
            auto *pixel = pixels + y*rowStride;
            const auto *opacity = mask.isNull() ? nullptr : mask.constScanLine(y);
            for (int x = 0; x < width; ++x, pixel += 4) {
                const float blend = opacity ? intensity * opacity[x] / 255.0f : intensity;
                if (blend == 0)
                    continue;
                const auto &r = axis[pixel[0]];
                const auto &g = axis[pixel[1]];
                const auto &b = axis[pixel[2]];
                // Each blue slice occupies 16 columns, with red across and green down.
                const auto offset = [stride](int red, int green, int blue) {
                    return green * stride + (blue * levels + red) * 4;
                };
                const auto bilinear = [&](int blue, int channel) {
                    const float top = interpolate(table[offset(r.lower, g.lower, blue) + channel],
                                                  table[offset(r.upper, g.lower, blue) + channel], r.fraction);
                    const float bottom = interpolate(table[offset(r.lower, g.upper, blue) + channel],
                                                     table[offset(r.upper, g.upper, blue) + channel], r.fraction);
                    return interpolate(top, bottom, g.fraction);
                };
                for (int channel = 0; channel < 3; ++channel) {
                    const float mapped = interpolate(bilinear(b.lower, channel),
                                                     bilinear(b.upper, channel), b.fraction);
                    pixel[channel] = std::lround(interpolate(pixel[channel], mapped, blend));
                }
            }
        }
    });
}
