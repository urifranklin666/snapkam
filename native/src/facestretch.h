#pragma once

#include <QList>
#include <QPointF>
#include <QSize>
#include <QVarLengthArray>
#include <algorithm>
#include <cmath>

// Face stretch: a Lens moves points of the face (the face model's vertices, by
// amounts in the model's own units), and the picture is pulled along with them.
// It is drawn as a grid over the whole frame whose vertices each carry where to
// read the picture from instead (scenarium/facestretch.glsl).
//
// The original's rule, read from its code (2026-12-03; native/lens-engine.md,
// "Face stretch: the original's rule"). The picture is carried rigidly with
// the points a Lens holds (moving least squares, Schaefer 2006), found for the
// middle of every cell of a coarse grid, then smoothed over about a fifth of a
// model unit and handed to the grid's corners.
struct StretchHold {
    QPointF from; // where the vertex is in the picture, frame pixels
    QPointF to;   // where the Lens moves it
    double hold;  // its weight: the Lens's own, 3 in those seen
};

struct StretchGrid {
    int columns = 0, rows = 0; // vertices
    QList<float> vertices;     // as warpGrid takes them: clip x, y and the read offset
};

// `scale` is picture pixels per model unit, the largest over the faces drawn.
inline StretchGrid stretchGrid(const QList<StretchHold> &controls, double scale, QSize frame)
{
    StretchGrid out;
    if (frame.isEmpty())
        return out;
    // The work is done on the frame fitted inside 720 by 1280, in cells of 16.
    const int inW = frame.width(), inH = frame.height();
    int boxW = 720, boxH = 1280;
    if (720LL * inH < 1280LL * inW)
        boxH = int(720LL * inH / inW);
    else
        boxW = int(1280LL * inW / inH);
    const double fit = std::min(double(boxH) / inH, double(boxW) / inW);
    const int workW = int(inW * fit), workH = int(inH * fit);
    const int cell = 16;
    const int W = (workW / cell + 1) & ~1, H = (workH / cell + 1) & ~1;
    if (W < 2 || H < 2)
        return out;
    const double cellW = double(workW) / W, cellH = double(workH) / H;
    const double sx = double(workW) / inW, sy = double(workH) / inH;

    struct Point {
        double px, py, qx, qy, w;
    };
    QList<Point> points;
    points.reserve(controls.size() + 4);
    for (const StretchHold &control : controls)
        if (control.hold > 0)
            points.append({control.to.x() * sx, control.to.y() * sy, control.from.x() * sx, control.from.y() * sy, control.hold});
    const qsizetype held = points.size();
    points.resize(held + 4);

    // Where the middle of each cell reads from, relative to itself, in work pixels.
    QList<QPointF> field(W * H), other(W * H);
    for (int j = 0; j < H && held > 0; ++j) {
        const double vy = (j + 0.5) * cellH;
        for (int i = 0; i < W; ++i) {
            const double vx = (i + 0.5) * cellW;
            // The frame's edges hold still: the four points of them level with this cell.
            points[held] = {vx, 0, vx, 0, 1};
            points[held + 1] = {0, vy, 0, vy, 1};
            points[held + 2] = {double(workW), vy, double(workW), vy, 1};
            points[held + 3] = {vx, double(workH), vx, double(workH), 1};
            double total = 0, psx = 0, psy = 0, qsx = 0, qsy = 0;
            QVarLengthArray<double, 128> weights(points.size());
            for (qsizetype k = 0; k < points.size(); ++k) {
                const Point &point = points[k];
                const double d = (vx - point.px) * (vx - point.px) + (vy - point.py) * (vy - point.py);
                const double w = point.w / std::max(d * d, 1e-12);
                weights[k] = w;
                total += w;
                psx += w * point.px;
                psy += w * point.py;
                qsx += w * point.qx;
                qsy += w * point.qy;
            }
            psx /= total, psy /= total, qsx /= total, qsy /= total;
            const double ax = vx - psx, ay = vy - psy;
            double fx = 0, fy = 0;
            for (qsizetype k = 0; k < points.size(); ++k) {
                const Point &point = points[k];
                const double phx = point.px - psx, phy = point.py - psy, qhx = point.qx - psx, qhy = point.qy - psy;
                const double dot = ax * phx + ay * phy, cross = ay * phx - ax * phy;
                fx += weights[k] * (qhx * dot - qhy * cross);
                fy += weights[k] * (qhx * cross + qhy * dot);
            }
            const double length = fx * fx + fy * fy;
            const double k = length > 0 ? std::sqrt((ax * ax + ay * ay) / length) : 0;
            field[j * W + i] = QPointF(k * fx + qsx - vx, k * fy + qsy - vy);
        }
    }

    // Smoothed: each corner takes the four cells around it, then a box of the radius each way.
    const double radius = std::max(1.0, 0.2 * scale * std::min(sx, sy));
    const auto at = [&](const QList<QPointF> &list, int x, int y) {
        return list[std::clamp(y, 0, H - 1) * W + std::clamp(x, 0, W - 1)];
    };
    for (int j = 0; j < H; ++j)
        for (int i = 0; i < W; ++i)
            other[j * W + i] = 0.25 * (at(field, i, j) + at(field, i, j + 1) + at(field, i + 1, j) + at(field, i + 1, j + 1));
    const int n = int(radius / cellW);
    const double partX = radius / cellW - n;
    for (int j = 0; j < H; ++j)
        for (int i = 0; i < W; ++i) {
            QPointF sum = partX * (at(other, i - n - 1, j) + at(other, i + n + 1, j));
            for (int k = -n; k <= n; ++k)
                sum += at(other, i + k, j);
            field[j * W + i] = sum;
        }
    // As the original has it: the whole cells from the cell's width, the part cell from its height.
    const double partY = radius / cellH - n;
    const double norm = 1.0 / ((2 * (n + partX) + 1) * (2 * (n + partY) + 1));
    out.columns = W + 1;
    out.rows = H + 1;
    out.vertices.resize(out.columns * out.rows * 4);
    const auto vertex = [&](int cx, int cy) { return out.vertices.data() + (cy * out.columns + cx) * 4; };
    for (int cy = 0; cy <= H; ++cy)
        for (int cx = 0; cx <= W; ++cx) {
            float *v = vertex(cx, cy);
            v[0] = float(-1 + cx * 2.0 / W);
            v[1] = float(1 - cy * 2.0 / H);
            v[2] = v[3] = 0;
        }
    for (int j = 0; j < H; ++j)
        for (int i = 0; i < W; ++i) {
            QPointF sum = partY * (at(field, i, j - n - 1) + at(field, i, j + n + 1));
            for (int k = -n; k <= n; ++k)
                sum += at(field, i, j + k);
            float *v = vertex(i + 1, j + 1);
            v[2] = float(sum.x() * norm * 2 / workW);
            v[3] = float(-sum.y() * norm * 2 / workH);
        }
    // The first column and the first row repeat their neighbours.
    for (int cy = 1; cy <= H; ++cy)
        std::copy_n(vertex(1, cy) + 2, 2, vertex(0, cy) + 2);
    for (int cx = 0; cx <= W; ++cx)
        std::copy_n(vertex(cx, 1) + 2, 2, vertex(cx, 0) + 2);
    return out;
}
