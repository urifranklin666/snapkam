#include "facemesh.h"
#include "renderrows.h"
#include <QDir>
#include <QFile>
#include <algorithm>
#include <cmath>

#include "ownfacetriangles.inc"

bool faceTrianglesFor(const QString &landmarksDirectory, bool withMouth, QList<Triangle> &triangles)
{
    static const bool own = qEnvironmentVariableIntValue("SNAPCAM_OWN_TRIANGLES");
    const QString path = QDir(landmarksDirectory).filePath(withMouth ? "triangulation_with_mouth.txt" : "triangulation.txt");
    if (!own && !landmarksDirectory.isEmpty() && QFile::exists(path))
        return readFaceTriangles(path, triangles);
    triangles.clear();
    if (withMouth) {
        for (const auto &t : ownFaceTrianglesWithMouth)
            triangles.append(Triangle{t[0], t[1], t[2]});
    } else {
        for (const auto &t : ownFaceTriangles)
            triangles.append(Triangle{t[0], t[1], t[2]});
    }
    return true;
}

bool readFaceTriangles(const QString &path, QList<Triangle> &triangles)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024)
        return false;
    QList<Triangle> parsed;
    while (!file.atEnd()) {
        const auto line = file.readLine().simplified();
        if (line.isEmpty())
            continue;
        const auto words = line.split(' ');
        if (words.size() != 3)
            return false;
        Triangle triangle;
        for (int i = 0; i < 3; ++i) {
            bool valid;
            const int index = words[i].toInt(&valid);
            if (!valid || index < 1 || index > 75)
                return false;
            triangle[i] = index - 1;
        }
        parsed.append(triangle);
    }
    if (parsed.isEmpty())
        return false;
    triangles = std::move(parsed);
    return true;
}

namespace {
struct Sample {
    const uchar *top;
    const uchar *bottom;
    int next;
    double dx, dy;

    double channel(int c) const
    {
        const auto upper = top[c] + dx * (top[next + c] - top[c]);
        const auto lower = bottom[c] + dx * (bottom[next + c] - bottom[c]);
        return (upper + dy * (lower - upper)) / 255.0;
    }
};

struct TextureView {
    const uchar *pixels;
    qsizetype stride;
    int width, height;

    explicit TextureView(const QImage &image)
        : pixels(image.constBits())
        , stride(image.bytesPerLine())
        , width(image.width())
        , height(image.height())
    {
    }
};

Sample sample(const TextureView &image, QPointF uv, bool mirrorU = false)
{
    if (mirrorU)
        uv.setX(1.0 - std::abs(std::fmod(std::abs(uv.x()), 2.0) - 1.0));
    const double x = std::clamp(uv.x() * image.width - 0.5, 0.0, double(image.width - 1));
    const double y = std::clamp(uv.y() * image.height - 0.5, 0.0, double(image.height - 1));
    const int left = int(x), top = int(y);
    const auto *pixel = image.pixels + image.stride * top + 4 * left;
    return { pixel, top + 1 < image.height ? pixel + image.stride : pixel, left + 1 < image.width ? 4 : 0,
        x - left, y - top };
}

using Rgb = std::array<double, 3>;

Rgb rgb(const Sample &s) { return { s.channel(0), s.channel(1), s.channel(2) }; }

double luma(const Rgb &c) { return 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2]; }

// The legacy retouch shader packs 64 blue slices in an 8-by-8 texture atlas.
Rgb whiten(const TextureView &lookup, const Rgb &input, double amount)
{
    const double blue = std::clamp(input[2], 0.0, 1.0) * 255 / 4;
    const int low = std::min(int(blue), 63);
    const auto slice = [&](int index) {
        return sample(lookup,
            { (64 * (index % 8) + 63 * input[0] + 0.5) / 512,
                (64 * (index / 8) + 63 * input[1] + 0.5) / 512 });
    };
    const auto a = slice(low), b = slice(std::min(low + 1, 63));
    Rgb result;
    for (int c = 0; c < 3; ++c) {
        const double mapped = a.channel(c) + (blue - low) * (b.channel(c) - a.channel(c));
        result[c] = input[c] + amount * (mapped - input[c]);
    }
    return result;
}

void retouchPixel(uchar *out, const TextureView &source, const TextureView &lookup, const FaceLayer &layer,
    const Sample &mask, const QPointF &screenUv)
{
    const Rgb original { out[0] / 255.0, out[1] / 255.0, out[2] / 255.0 };
    Rgb result = original;
    const double skin = mask.channel(0) * layer.softSkin;
    if (skin > 0) {
        constexpr QPointF offsets[] = { { -0.00694444, 0.00390625 }, { -0.00694444, -0.00546875 },
            { 0.00972222, 0.00390625 }, { 0.00972222, -0.00546875 } };
        const double center = luma(original) + 1e-6;
        const double exponent = -0.5 / (layer.skinRadius * layer.skinRadius);
        double sum = 1;
        for (const auto &offset : offsets) {
            const auto neighbor = rgb(sample(source, screenUv + offset));
            const double brightness = luma(neighbor);
            if (brightness == 0)
                continue;
            const double logRatio = std::log(brightness / center);
            const double weight = 0.36787944 * std::exp(exponent * logRatio * logRatio);
            sum += weight;
            for (int c = 0; c < 3; ++c)
                result[c] += weight * neighbor[c];
        }
        for (int c = 0; c < 3; ++c)
            result[c] = original[c] + skin * (result[c] / sum - original[c]);
    }

    const double eyes = mask.channel(2);
    const double sharpen = eyes * layer.sharpenEyes;
    if (sharpen > 0) {
        const double dx = double(source.width) / source.height / 1280;
        const double dy = 1.0 / 1280;
        Rgb neighbors { };
        for (const auto &offset :
            { QPointF(-dx, -dy), QPointF(dx, -dy), QPointF(-dx, dy), QPointF(dx, dy) }) {
            const auto s = sample(source, screenUv + offset);
            for (int c = 0; c < 3; ++c)
                neighbors[c] += s.channel(c);
        }
        for (int c = 0; c < 3; ++c)
            result[c] = std::clamp(result[c] + sharpen * (4 * result[c] - neighbors[c]), 0.0, 1.0);
    }
    const double whitening = eyes * layer.whitenEyes + mask.channel(1) * layer.whitenTeeth;
    if (whitening > 0)
        result = whiten(lookup, result, whitening);
    for (int c = 0; c < 3; ++c)
        out[c] = std::lround(std::clamp(result[c], 0.0, 1.0) * 255);
}

double cross(const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); }
}

void drawFaceLayer(QImage &frame, const FacePoints &points, const FaceLayer &layer,
    const QList<Triangle> &triangles, const QImage &camera)
{
    const bool fromCamera = layer.blend == FaceLayer::Blend::Camera;
    const bool retouch = layer.blend == FaceLayer::Blend::Retouch;
    const QImage &texture = fromCamera ? camera : layer.texture;
    if (frame.format() != QImage::Format_RGBA8888 || texture.format() != QImage::Format_RGBA8888
        || (!layer.mask.isNull() && layer.mask.format() != QImage::Format_RGBA8888)
        || (retouch && layer.mask.isNull()) || layer.opacity <= 0)
        return;
    const QImage original = retouch ? frame : QImage { };
    const TextureView screen(original), colorMap(texture), maskMap(layer.mask);
    const int width = frame.width(), height = frame.height();
    // A pixel on a shared triangle edge belongs to the layer exactly once.
    QImage covered(frame.size(), QImage::Format_Grayscale8);
    covered.fill(0);
    auto *pixels = frame.bits();
    auto *coverage = covered.bits();
    const int stride = frame.bytesPerLine(), coverageStride = covered.bytesPerLine();
    renderRows(frame.height(), [&](int first, int end) {
        for (const auto &[i, j, k] : triangles) {
            const QPointF a = points[i], b = points[j], c = points[k];
            const QPointF ab = b - a, ac = c - a;
            const double area = cross(ab, ac);
            if (std::abs(area) < 0.001)
                continue;
            const int left = std::max(0, int(std::floor(std::min({ a.x(), b.x(), c.x() }))));
            const int right = std::min(frame.width() - 1, int(std::ceil(std::max({ a.x(), b.x(), c.x() }))));
            const int top = std::max(first, int(std::floor(std::min({ a.y(), b.y(), c.y() }))));
            const int bottom = std::min(end - 1, int(std::ceil(std::max({ a.y(), b.y(), c.y() }))));
            for (int y = top; y <= bottom; ++y) {
                auto *row = pixels + y * stride;
                auto *used = coverage + y * coverageStride;
                for (int x = left; x <= right; ++x) {
                    if (used[x])
                        continue;
                    const QPointF delta(x + 0.5 - a.x(), y + 0.5 - a.y());
                    const double v = cross(delta, ac) / area, w = cross(ab, delta) / area, u = 1 - v - w;
                    if (std::min({ u, v, w }) < -1e-8)
                        continue;
                    used[x] = 1;
                    const auto uv = [&](const FacePoints &coords) {
                        return coords[i] * u + coords[j] * v + coords[k] * w;
                    };
                    const QPointF screenUv((x + 0.5) / width, (y + 0.5) / height);
                    if (retouch) {
                        retouchPixel(row + 4 * x, screen, colorMap, layer, sample(maskMap, uv(layer.maskUv)),
                            screenUv);
                        continue;
                    }
                    const auto color
                        = sample(colorMap, fromCamera ? screenUv : uv(layer.uv), layer.mirrorTextureU);
                    double alpha = layer.opacity * color.channel(3);
                    if (!layer.mask.isNull())
                        alpha *= sample(maskMap, uv(layer.maskUv), layer.mirrorMaskU).channel(0);
                    if (layer.blend == FaceLayer::Blend::Hue) {
                        auto *pixel = row + x * 4;
                        const auto base = QColor::fromRgb(pixel[0], pixel[1], pixel[2]);
                        const auto blend = QColor::fromRgbF(color.channel(0), color.channel(1), color.channel(2));
                        const auto hue = QColor::fromHslF(std::max(0.0f, blend.hslHueF()),
                            base.hslSaturationF(), base.lightnessF());
                        const int channels[] = { hue.red(), hue.green(), hue.blue() };
                        for (int c = 0; c < 3; ++c)
                            pixel[c] = std::lround(pixel[c] + alpha * (channels[c] - pixel[c]));
                        continue;
                    }
                    for (int channel = 0; channel < 3; ++channel) {
                        auto &value = row[x * 4 + channel];
                        const double base = value / 255.0, blend = color.channel(channel);
                        double mixed = fromCamera ? blend : base * blend;
                        if (layer.blend == FaceLayer::Blend::SoftLight) {
                            mixed = (1 - 2 * blend) * base * base + 2 * base * blend;
                        }
                        value = std::lround(255 * std::clamp(base + alpha * (mixed - base), 0.0, 1.0));
                    }
                }
            }
        }
    });
}
