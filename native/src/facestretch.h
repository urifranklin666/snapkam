#pragma once

#include <QList>
#include <QPointF>
#include <QSize>
#include <algorithm>
#include <cmath>

// Face stretch: a Lens moves points of the face (Candide vertices, by amounts
// in the model's own units), and the picture is pulled along with them. The
// engine draws it as a grid of 47 by 27 vertices over the whole frame, each
// carrying where to read the picture from instead (scenarium/facestretch.glsl).
//
// How the engine spreads the points' movements over that grid is not known.
// Here every grid vertex takes the average movement of the points near where
// they end up, weighted by a Gaussian of the distance, and fading to nothing
// away from the face.
struct StretchSettings {
    // Reach and fade were fitted to two captures of the original on one Lens
    // (see native/lens-engine.md). The gain was not: 1 is the Lens's own amounts.
    double sigma = 0.4;  // reach of a point, in eye distances
    double floor = 0.05; // added to the summed weights: how fast the pull fades away from the face
    double gain = 1.0;   // scales every movement
    int columns = 47, rows = 27;
};

// Adds one face's pull to `shifts` (one per grid vertex, row by row from the
// top, in frame pixels: where to read from, relative to the vertex).
// `points` are where the face's points are now, `moves` how far the Lens
// moves each (frame pixels), `eyeDistance` the face's size.
inline void addStretch(QList<QPointF> &shifts, const QList<QPointF> &points, const QList<QPointF> &moves, double eyeDistance,
                       QSize frame, const StretchSettings &settings = {})
{
    const int count = settings.columns * settings.rows;
    if (shifts.size() != count)
        shifts = QList<QPointF>(count);
    if (points.size() != moves.size() || eyeDistance <= 0 || frame.isEmpty())
        return;
    const double sigma = settings.sigma * eyeDistance;
    for (int y = 0; y < settings.rows; ++y) {
        for (int x = 0; x < settings.columns; ++x) {
            const QPointF grid(x * frame.width() / double(settings.columns - 1), y * frame.height() / double(settings.rows - 1));
            QPointF pull;
            double total = settings.floor;
            for (qsizetype i = 0; i < points.size(); ++i) {
                // A point that moves carries the picture to where it lands, so
                // the grid vertex there reads from where the point came from.
                const QPointF away = grid - (points[i] + moves[i] * settings.gain);
                const double distance = (away.x() * away.x() + away.y() * away.y()) / (sigma * sigma);
                if (distance > 32)
                    continue;
                const double weight = std::exp(-0.5 * distance);
                total += weight;
                pull += moves[i] * weight;
            }
            shifts[y * settings.columns + x] -= pull * (settings.gain / total);
        }
    }
}

// The grid as the warp draw takes it: per vertex, position in clip
// coordinates (x right, y up) and the read offset in the same units.
inline QList<float> stretchVertices(const QList<QPointF> &shifts, QSize frame, const StretchSettings &settings = {})
{
    QList<float> out;
    if (shifts.size() != settings.columns * settings.rows || frame.isEmpty())
        return out;
    out.reserve(shifts.size() * 4);
    for (int y = 0; y < settings.rows; ++y)
        for (int x = 0; x < settings.columns; ++x) {
            const QPointF shift = shifts[y * settings.columns + x];
            out << float(2.0 * x / (settings.columns - 1) - 1) << float(1 - 2.0 * y / (settings.rows - 1))
                << float(2 * shift.x() / frame.width()) << float(-2 * shift.y() / frame.height());
        }
    return out;
}
