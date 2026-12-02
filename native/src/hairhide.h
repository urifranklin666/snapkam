#pragma once

// Hiding the wearer's own hair, for Lenses that put a wig on.
//
// **This is not the original's method, and is the second choice.** The hair
// template ships a model of its own ("bald_model.dnn") that repaints the head
// bald, and the engine runs it (baldhead.h). This stands in where that model
// cannot be run. Here a hair mask (tools/hair_mask.py) says where
// the hair is, and the hair is painted over: with the wearer's skin colour
// where the skull is, and with what surrounds the hair everywhere else. The
// skull is an ellipse placed from the eyes and the chin. The result is plain
// (no scalp shading to speak of, no ears where hair covered them) and is
// meant to sit under a wig, not to be looked at.

#include <QImage>
#include <QList>
#include <QPainter>
#include <QPointF>
#include <algorithm>
#include <cmath>
#include <vector>

namespace hairhide {

struct Plane {
    int width = 0, height = 0;
    std::vector<float> r, g, b, w; // colour (already times weight while filling) and weight
    Plane(int width, int height) : width(width), height(height), r(size_t(width) * height), g(r.size()), b(r.size()), w(r.size()) {}
    size_t at(int x, int y) const { return size_t(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1); }
};

// Fills in the colour where the weight is low from where it is high: the
// picture is halved until every point has some colour ("push"), then built up
// again, each level taking from the coarser one what it lacks ("pull").
// On entry `plane` holds plain colours and weights 0 to 1; on return, colours everywhere.
inline void pushPull(Plane &plane)
{
    for (size_t i = 0; i < plane.w.size(); ++i) {
        plane.r[i] *= plane.w[i];
        plane.g[i] *= plane.w[i];
        plane.b[i] *= plane.w[i];
    }
    std::vector<Plane> levels;
    levels.push_back(plane);
    while (levels.back().width > 1 || levels.back().height > 1) {
        const Plane &fine = levels.back();
        Plane coarse(std::max(1, (fine.width + 1) / 2), std::max(1, (fine.height + 1) / 2));
        for (int y = 0; y < coarse.height; ++y) {
            for (int x = 0; x < coarse.width; ++x) {
                float r = 0, g = 0, b = 0, w = 0;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        if (2 * x + dx >= fine.width || 2 * y + dy >= fine.height)
                            continue;
                        const size_t i = fine.at(2 * x + dx, 2 * y + dy);
                        r += fine.r[i], g += fine.g[i], b += fine.b[i], w += fine.w[i];
                    }
                // Kept as an average colour with a weight of at most one, so a well-covered
                // block does not outweigh its neighbours on the way back up.
                const size_t o = coarse.at(x, y);
                const float keep = w > 1 ? 1 / w : 1;
                coarse.r[o] = r * keep, coarse.g[o] = g * keep, coarse.b[o] = b * keep, coarse.w[o] = std::min(w, 1.0f);
            }
        }
        levels.push_back(std::move(coarse));
    }
    // The coarsest level stands for the whole picture: plain colours from here on.
    for (qsizetype level = qsizetype(levels.size()) - 1; level >= 0; --level) {
        Plane &fine = levels[size_t(level)];
        const Plane *coarse = level + 1 < qsizetype(levels.size()) ? &levels[size_t(level) + 1] : nullptr;
        for (int y = 0; y < fine.height; ++y) {
            for (int x = 0; x < fine.width; ++x) {
                const size_t i = fine.at(x, y);
                float r = 0, g = 0, b = 0;
                if (coarse) {
                    // The coarser level, read between its points.
                    const float fx = (x + 0.5f) / 2 - 0.5f, fy = (y + 0.5f) / 2 - 0.5f;
                    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                    const float tx = fx - x0, ty = fy - y0;
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx) {
                            const float share = (dx ? tx : 1 - tx) * (dy ? ty : 1 - ty);
                            const size_t c = coarse->at(x0 + dx, y0 + dy);
                            r += coarse->r[c] * share, g += coarse->g[c] * share, b += coarse->b[c] * share;
                        }
                }
                const float w = fine.w[i];
                fine.r[i] = fine.r[i] + (1 - w) * r;
                fine.g[i] = fine.g[i] + (1 - w) * g;
                fine.b[i] = fine.b[i] + (1 - w) * b;
                fine.w[i] = 1;
            }
        }
    }
    plane = std::move(levels.front());
}

// Where a face's skull is, from its 68 points (the usual layout: jaw 0 to 16, eyes 36 to 47).
struct Skull {
    QPointF centre, across, up; // `across` and `up` are unit vectors
    double halfWidth = 0, halfHeight = 0;
    bool valid = false;
    // 1 well inside, 0 outside, soft over the last sixth.
    double inside(QPointF point) const
    {
        const QPointF d = point - centre;
        const double a = (d.x() * across.x() + d.y() * across.y()) / halfWidth, b = (d.x() * up.x() + d.y() * up.y()) / halfHeight;
        const double radius = std::sqrt(a * a + b * b);
        return std::clamp((1.0 - radius) * 6, 0.0, 1.0);
    }
};

inline Skull skullOf(const QList<QPointF> &points)
{
    Skull skull;
    if (points.size() < 68)
        return skull;
    QPointF left, right;
    for (int i = 36; i < 42; ++i)
        left += points[i] / 6;
    for (int i = 42; i < 48; ++i)
        right += points[i] / 6;
    const QPointF between = right - left, middle = (left + right) / 2, toBrow = middle - points[8];
    const double eyes = std::hypot(between.x(), between.y()), face = std::hypot(toBrow.x(), toBrow.y());
    if (!(eyes > 1) || !(face > 1))
        return skull;
    skull.across = between / eyes;
    // Up is square to the eye line, on the side away from the chin.
    skull.up = QPointF(skull.across.y(), -skull.across.x());
    if (skull.up.x() * toBrow.x() + skull.up.y() * toBrow.y() < 0)
        skull.up = -skull.up;
    // By the usual proportions of a head: about two and a half eye distances wide, its top
    // some 1.85 eye distances above the eyes.
    skull.centre = middle + skull.up * (0.35 * eyes);
    skull.halfWidth = 1.25 * eyes;
    skull.halfHeight = 1.5 * eyes;
    skull.valid = true;
    return skull;
}

} // namespace hairhide

// `frame` with the hair that `hair` marks (white where hair is; any size) painted over.
// `faces` are the tracked faces' points in the frame's pixels. Without a mask the frame
// comes back as it is; without a face the hair is filled from its surroundings only.
inline QImage hideHair(const QImage &frame, const QImage &hair, const QList<QList<QPointF>> &faces)
{
    using namespace hairhide;
    if (frame.isNull() || hair.isNull())
        return frame;
    const int width = std::min(320, frame.width()), height = std::max(1, int(std::lround(double(frame.height()) * width / frame.width())));
    const QImage small = frame.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB888);
    const QImage mask = hair.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    // The mask, widened by two points and softened: loose strands lie just outside what the model marks.
    std::vector<float> share(size_t(width) * height), wide(share.size());
    for (int y = 0; y < height; ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < width; ++x)
            share[size_t(y) * width + x] = row[x] / 255.0f;
    }
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            float most = 0;
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx)
                    if (dx * dx + dy * dy <= 5 && x + dx >= 0 && x + dx < width && y + dy >= 0 && y + dy < height)
                        most = std::max(most, share[size_t(y + dy) * width + x + dx]);
            wide[size_t(y) * width + x] = std::clamp(most * 1.6f, 0.0f, 1.0f);
        }
    bool any = false;
    for (float value : wide)
        any = any || value > 0.05f;
    if (!any)
        return frame;
    // What surrounds the hair, carried in over it.
    Plane around(width, height);
    for (int y = 0; y < height; ++y) {
        const uchar *row = small.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const size_t i = size_t(y) * width + x;
            around.r[i] = row[x * 3], around.g[i] = row[x * 3 + 1], around.b[i] = row[x * 3 + 2];
            around.w[i] = std::clamp(1 - wide[i] * 3, 0.0f, 1.0f);
        }
    }
    pushPull(around);
    const double toSmall = double(width) / frame.width();
    struct Head {
        Skull skull;
        float r = 0, g = 0, b = 0;
    };
    QList<Head> heads;
    for (const auto &points : faces) {
        Head head;
        head.skull = skullOf(points);
        if (!head.skull.valid)
            continue;
        // Skin: the bridge of the nose and both cheeks, where neither hair nor shadow usually falls.
        int counted = 0;
        for (const QPointF &at : {points[27], points[28], points[29], (points[2] + points[31]) / 2, (points[14] + points[35]) / 2}) {
            const int x = int(std::lround(at.x() * toSmall)), y = int(std::lround(at.y() * toSmall));
            if (x < 0 || y < 0 || x >= width || y >= height || wide[size_t(y) * width + x] > 0.3f)
                continue;
            const uchar *pixel = small.constScanLine(y) + x * 3;
            head.r += pixel[0], head.g += pixel[1], head.b += pixel[2];
            ++counted;
        }
        if (!counted)
            continue;
        head.r /= counted, head.g /= counted, head.b /= counted;
        heads.append(head);
    }
    QImage paint(width, height, QImage::Format_ARGB32);
    for (int y = 0; y < height; ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(paint.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const size_t i = size_t(y) * width + x;
            float r = around.r[i], g = around.g[i], b = around.b[i];
            for (const Head &head : std::as_const(heads)) {
                const QPointF here((x + 0.5) / toSmall, (y + 0.5) / toSmall);
                const float inside = float(head.skull.inside(here));
                if (inside <= 0)
                    continue;
                // A little darker toward the rim, so the head reads as round.
                const QPointF d = here - head.skull.centre;
                const double a = (d.x() * head.skull.across.x() + d.y() * head.skull.across.y()) / head.skull.halfWidth,
                             c = (d.x() * head.skull.up.x() + d.y() * head.skull.up.y()) / head.skull.halfHeight;
                const float shade = 1 - 0.22f * float(std::min(1.0, a * a + c * c));
                r += (head.r * shade - r) * inside, g += (head.g * shade - g) * inside, b += (head.b * shade - b) * inside;
            }
            row[x] = qRgba(int(std::clamp(r, 0.0f, 255.0f)), int(std::clamp(g, 0.0f, 255.0f)), int(std::clamp(b, 0.0f, 255.0f)),
                           int(wide[i] * 255));
        }
    }
    QImage out = frame.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(out.rect(), paint.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    painter.end();
    return out.convertToFormat(frame.format());
}
