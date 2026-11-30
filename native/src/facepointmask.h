#pragma once

// A mask of the tracked faces, for cameras a Lens masks to the face
// (a segmentation texture with `selectedMask` "face"). The original gets
// it from a model; here it is drawn from the 68 tracked points: white
// inside the jaw line and a forehead line a little above the brows.

#include <QImage>
#include <QList>
#include <QPainter>
#include <QPointF>
#include <QPolygonF>
#include <algorithm>
#include <cmath>

// `faces` are 68 points each (the usual layout), in the frame's pixels.
inline QImage faceMaskFromPoints(const QList<QList<QPointF>> &faces, QSize size)
{
    // Drawn small and scaled up, which softens the edge.
    const int width = std::min(256, std::max(1, size.width()));
    const int height = std::max(1, int(std::lround(double(size.height()) * width / std::max(1, size.width()))));
    QImage mask(width, height, QImage::Format_Grayscale8);
    mask.fill(Qt::black);
    QPainter painter(&mask);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    const double scale = double(width) / std::max(1, size.width());
    for (const auto &points : faces) {
        if (points.size() < 68)
            continue;
        QPointF left, right;
        for (int i = 36; i < 42; ++i)
            left += points[i] / 6;
        for (int i = 42; i < 48; ++i)
            right += points[i] / 6;
        const QPointF toBrow = (left + right) / 2 - points[8];
        const double eyes = std::hypot(right.x() - left.x(), right.y() - left.y()), face = std::hypot(toBrow.x(), toBrow.y());
        if (!(eyes > 1) || !(face > 1))
            continue;
        const QPointF up = toBrow / face;
        QPolygonF outline;
        for (int i = 0; i <= 16; ++i)
            outline << points[i] * scale;
        // Back over the forehead: the brows, raised by about two thirds of the eye distance.
        for (int i = 26; i >= 17; --i)
            outline << (points[i] + up * (0.65 * eyes)) * scale;
        painter.drawPolygon(outline);
    }
    painter.end();
    return mask.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}
