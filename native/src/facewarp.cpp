#include "facewarp.h"
#include "renderrows.h"
#include "sceneaccess.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace {
using namespace scene;
using Anchor = LiquifyPoint::Anchor;

// A Head's attachment point type. Older scenes store the field twice (with the
// same value), which field() treats as ambiguous: the first is taken.
int attachmentType(const QJsonArray &head)
{
    for (const auto &entry : head)
        if (entry.toObject().value("name") == "attachmentPointType")
            return entry.toObject().value("value").toInt(-1);
    return -1;
}

std::optional<Anchor> anchor(const QJsonArray &head)
{
    // These four barycentric bindings were identified in the reference renderer's
    // projected point uniforms. Other bindings require the full attachment mesh.
    const struct Binding {
        Anchor anchor;
        std::array<int, 3> indices;
        std::array<float, 3> weights;
    } bindings[] = {
        // Left and right as in the picture. The model's +x is the picture's right
        // (vertex 53 at x = -0.47 pairs with landmark 36), so vertices 67 and 72
        // (x = +0.3) are the eye on the right. These two were the other way round
        // until a Lens with unequal radii showed it (28830247228).
        { Anchor::RightEye, { 67, 72, 70 }, { 0.5f, 0.5f, 0 } },
        { Anchor::LeftEye, { 73, 70, 70 }, { 0.5f, 0.5f, 0 } },
        { Anchor::Nose, { 94, 5, 75 }, { 0.3537344f, 0.6462656f, 0 } },
        { Anchor::Mouth, { 83, 40, 8 }, { 0, 0.71458995f, 0.2854099f } },
    };
    std::array<int, 3> indices;
    std::array<float, 3> weights;
    for (int i = 0; i < 3; ++i) {
        indices[i] = field(head, QString("attachedBarycentricVertexIndex%1").arg(i)).value("value").toInt(-1);
        weights[i]
            = field(head, QString("attachedBarycentricVertexWeight%1").arg(i)).value("value").toDouble(-1);
    }
    for (const auto &binding : bindings) {
        const auto matches = [&](int i) {
            return std::abs(weights[i] - binding.weights[i]) < 1e-5f &&
                   (binding.weights[i] == 0 || indices[i] == binding.indices[i]);
        };
        if (matches(0) && matches(1) && matches(2))
            return binding.anchor;
    }
    // An eyeball attachment: the middle of that eye. 4 is the eye on the left of the picture.
    const int type = attachmentType(head);
    if (type == 4 || type == 5)
        return type == 4 ? Anchor::LeftEye : Anchor::RightEye;
    if (std::all_of(indices.begin(), indices.end(), [](int index) { return index >= 0; }))
        return Anchor::Other;
    return { };
}

QList<StretchControl> stretchControls(const QJsonArray &component)
{
    // Corresponding CANDIDE vertices and 68-point image landmarks. Unmapped
    // vertices (including the extra two in this layout) have no native tracker.
    constexpr struct {
        int vertex, landmark;
    } mapping[] { { 26, 35 }, { 59, 31 }, { 5, 30 }, { 6, 33 }, { 94, 28 }, { 111, 34 }, { 112, 32 },
        { 53, 36 }, { 98, 37 }, { 104, 38 }, { 56, 39 }, { 110, 40 }, { 100, 41 }, { 23, 42 }, { 103, 43 },
        { 97, 44 }, { 20, 45 }, { 99, 46 }, { 109, 47 }, { 48, 17 }, { 49, 19 }, { 50, 21 }, { 17, 22 },
        { 16, 24 }, { 15, 26 }, { 64, 48 }, { 7, 51 }, { 31, 54 }, { 8, 57 }, { 79, 53 }, { 80, 49 },
        { 85, 55 }, { 86, 59 }, { 89, 60 }, { 87, 62 }, { 88, 64 }, { 40, 66 }, { 65, 7 }, { 10, 8 },
        { 32, 9 }, { 62, 0 }, { 61, 2 }, { 63, 4 }, { 29, 16 }, { 28, 14 }, { 30, 12 } };
    std::array<QPointF, 115> offsets { };
    for (const auto &item : group(component, "deformationDataBinary")) {
        const auto feature = item.toObject().value("children").toArray();
        const auto points = field(feature, "featurePoints").value("value").toArray();
        const auto intensity = field(feature, "featureIntensity").value("value");
        if (points.size() != qsizetype(offsets.size()) || !intensity.isDouble() || std::abs(intensity.toDouble()) > 2)
            return { };
        for (int i = 0; i < points.size(); ++i) {
            const auto point = points[i].toObject();
            const auto values = point.value("values").toArray();
            if (point.value("index").toInt(-1) != i || values.size() != 4 || !values[0].isDouble()
                || (values[0].toDouble() != 0 && values[0].toDouble() != 3) || !values[1].isDouble()
                || !values[2].isDouble() || values[3].toDouble(1) != 0)
                return { };
            offsets[i] += QPointF(values[1].toDouble(), values[2].toDouble()) * intensity.toDouble();
        }
    }
    QList<StretchControl> controls;
    for (const auto &pair : mapping)
        controls.append({ pair.landmark, offsets[pair.vertex] });
    if (std::none_of(controls.begin(), controls.end(), [](const auto &c) { return !c.delta.isNull(); }))
        controls.clear();
    return controls;
}

void collect(const QJsonArray &objects, FaceWarpSettings &settings, bool supportsStretch)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        QJsonArray head, warp;
        for (const auto &item : group(object, "components")) {
            const auto component = item.toObject().value("children").toArray();
            if (!field(component, "isenabled").value("value").toBool(true))
                continue;
            const auto type = value(component, "type");
            const int attachment = type == "Component.Head" ? attachmentType(component) : -1;
            if (attachment == 2 || attachment == 4 || attachment == 5)
                head = component;
            if (supportsStretch && type == "Component.FaceStretchVisual"
                && field(component, "addZeroWeightPoints").value("value").toBool()
                && field(component, "renderorder").value("value").toInt(-1) == 7) {
                const int slot = field(component, "faceIndex").value("value").toInt(-1);
                if (slot >= 0 && slot < 2 && settings.stretch[slot].isEmpty())
                    settings.stretch[slot] = stretchControls(component);
            }
            if (type == "Component.LiquifyVisual")
                warp = component;
        }
        if (!warp.isEmpty() && !head.isEmpty()) {
            const auto binding = anchor(head);
            const int face = field(head, "faceIndex").value("value").toInt(-1);
            const double radius = field(warp, "radius").value("value").toDouble();
            const double coefficient = field(warp, "coefficient").value("value").toDouble(-1);
            if (binding && face >= 0 && face < 2 && radius > 0 && radius <= 100 && coefficient > 0
                && coefficient <= 10)
            {
                LiquifyPoint point { face, *binding, float(radius), float(coefficient) };
                point.component = value(warp, "uid");
                for (int i = 0; i < 3; ++i) {
                    point.vertices[size_t(i)]
                        = field(head, QString("attachedBarycentricVertexIndex%1").arg(i)).value("value").toInt(0);
                    point.weights[size_t(i)] = float(
                        field(head, QString("attachedBarycentricVertexWeight%1").arg(i)).value("value").toDouble(0));
                }
                settings.liquify.append(point);
            }
        }
        collect(group(object, "children"), settings, supportsStretch);
    }
}

QPointF location(const FacePoints &face, Anchor anchor)
{
    switch (anchor) {
    case Anchor::LeftEye:
        return (face[36] + face[39]) * 0.5;
    case Anchor::RightEye:
        return (face[42] + face[45]) * 0.5;
    case Anchor::Nose:
        return face[29];
    case Anchor::Mouth:
        return face[66];
    }
    return { };
}

struct Circle {
    QPointF center;
    double radiusSquared, exponent;
};

// The original 640x360 draw uploads 47 by 27 (destination, offset) vertices
// with a bottom-left to top-right diagonal in each cell.
struct StretchGrid {
    static constexpr int columns = 47, rows = 27;
    std::array<QPointF, columns * rows> vertices { };
    bool active = false;

    void add(const FacePoints &face, const QList<StretchControl> &controls, QSize size)
    {
        QPointF right = face[45] - face[36];
        const double span = std::hypot(right.x(), right.y());
        if (controls.isEmpty() || span < 1)
            return;
        right /= span;
        const QPointF down(-right.y(), right.x());
        active = true;
        // A smooth reconstruction of the measured backward field. The radius
        // and axis gains are in outer-eye spans and were fitted on one portrait.
        const double sigma = .21 * span;
        for (int y = 0; y < rows; ++y) {
            for (int x = 0; x < columns; ++x) {
                const QPointF grid(
                    x * size.width() / double(columns - 1), y * size.height() / double(rows - 1));
                QPointF delta;
                double total = .1;
                for (const auto &control : controls) {
                    const auto distance = grid - face[control.landmark];
                    const double radius2 = QPointF::dotProduct(distance, distance) / (sigma * sigma);
                    if (radius2 > 32)
                        continue;
                    const double influence = std::exp(-.5 * radius2);
                    total += influence;
                    delta += influence * control.delta;
                }
                vertices[y * columns + x]
                    += (span / total) * (-.45 * delta.x() * right + .85 * delta.y() * down);
            }
        }
    }

    QPointF sample(double gx, int row, double fy) const
    {
        const int col = int(gx);
        const double fx = gx - col;
        const auto *top = vertices.data() + row * columns + col, *bottom = top + columns;
        if (fx + fy <= 1)
            return top[0] * (1 - fx - fy) + top[1] * fx + bottom[0] * fy;
        return bottom[1] * (fx + fy - 1) + top[1] * (1 - fy) + bottom[0] * (1 - fx);
    }
};
}

FaceWarpSettings readFaceWarps(const QJsonArray &records)
{
    FaceWarpSettings settings;
    const bool stretch = field(records, "faceStretchAlgorithm").value("value").toInt(-1) == 0
        && field(records, "faceStretchBatchingStrategy").value("value").toInt(-1) == 0;
    collect(group(records, "sceneobjects"), settings, stretch);
    return settings;
}

void applyFaceWarps(QImage &image, const QList<FacePoints> &faces, const FaceWarpSettings &settings)
{
    if (faces.isEmpty() || settings.isEmpty() || image.format() != QImage::Format_RGBA8888)
        return;
    StretchGrid grid;
    QList<Circle> circles;
    QRect bounds;
    for (int slot = 0; slot < std::min<qsizetype>(faces.size(), 2); ++slot) {
        const auto &face = faces[slot];
        grid.add(face, settings.stretch[slot], image.size());
        const QPointF eyes = location(face, Anchor::RightEye) - location(face, Anchor::LeftEye);
        const double pixelsPerCm = std::hypot(eyes.x(), eyes.y()) / 6.28;
        for (const auto &point : settings.liquify) {
            if (point.faceIndex != slot || point.coefficient == 1 || point.anchor == Anchor::Other)
                continue;
            const auto center = location(face, point.anchor);
            const double radius = point.radius * pixelsPerCm;
            if (!(radius > 0))
                continue;
            circles.append({ center, radius * radius, (point.coefficient - 1) * .5 });
            bounds
                |= QRectF(center - QPointF(radius, radius), QSizeF(2 * radius, 2 * radius)).toAlignedRect();
        }
    }
    bounds = grid.active ? image.rect() : bounds.intersected(image.rect());
    if (bounds.isEmpty())
        return;
    const QImage input = image;
    auto *dest = image.bits();
    const auto stride = image.bytesPerLine();
    const double gridScaleX = (grid.columns - 1) / double(image.width()),
                 gridScaleY = (grid.rows - 1) / double(image.height());
    renderRows(bounds.height(), [&](int first, int end) {
        for (int y = bounds.y() + first; y < bounds.y() + end; ++y) {
            auto *row = dest + y * stride;
            const double gy = (y + .5) * gridScaleY;
            for (int x = bounds.left(); x <= bounds.right(); ++x) {
                const QPointF stretch
                    = grid.active ? grid.sample((x + .5) * gridScaleX, int(gy), gy - int(gy)) : QPointF { };
                QPointF shift = stretch;
                for (const auto &circle : std::as_const(circles)) {
                    const QPointF delta = QPointF(x, y) + stretch - circle.center;
                    const double ratio = QPointF::dotProduct(delta, delta) / circle.radiusSquared;
                    if (ratio < 1)
                        shift += delta * (std::pow(std::max(ratio, 1.0 / 1280), circle.exponent) - 1);
                }
                if (std::abs(shift.x()) + std::abs(shift.y()) < .001)
                    continue;
                const double sx = std::clamp(x + shift.x(), 0., double(input.width() - 1));
                const double sy = std::clamp(y + shift.y(), 0., double(input.height() - 1));
                const int x0 = int(sx), x1 = std::min(x0 + 1, input.width() - 1), y0 = int(sy);
                const auto *top = input.constScanLine(y0),
                           *bottom = input.constScanLine(std::min(y0 + 1, input.height() - 1));
                for (int c = 0; c < 3; ++c) {
                    const double a = top[4 * x0 + c] + (sx - x0) * (top[4 * x1 + c] - top[4 * x0 + c]);
                    const double b
                        = bottom[4 * x0 + c] + (sx - x0) * (bottom[4 * x1 + c] - bottom[4 * x0 + c]);
                    row[4 * x + c] = std::lround(a + (sy - y0) * (b - a));
                }
            }
        }
    });
}
