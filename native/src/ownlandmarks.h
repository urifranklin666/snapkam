#pragma once

#include "facetrack.h"

#include <QByteArray>
#include <QString>
#include <QtEndian>
#include <array>
#include <cmath>
#include <complex>
#include <vector>

// The 75 face points from the mesh model's 468, by a map of our own in place of the
// three-point table (facetrack.h, meshMap): TrackingData/OwnLandmarks.bin, written by
// tools/make_landmark_map.py (the layout is in its heading). The mesh is laid over a mean mesh
// by a similarity; in that frame every point is one linear sum of all the mesh's coordinates, so
// a point can move with the head's turn and the face's expression the way the original's
// landmarks do (the jaw line most). It was fitted to the original's landmarks over recorded
// frames and pictures of many people; see "Our own head fit and landmark map" in lens-engine.md.
struct OwnLandmarkMap {
    bool valid = false;
    std::array<std::complex<double>, 468> mean; // the mesh the frame is taken from, centred
    std::vector<float> middle;                   // 936: what is taken off the framed mesh, x then y
    std::vector<float> matrix;                   // 150 rows of 936: the points' x, then their y
    std::vector<float> constant;                 // 150
};

inline bool readOwnLandmarkMap(const QByteArray &data, OwnLandmarkMap &map, QString &error)
{
    map = {};
    const qsizetype floats = 468 * 2 + 936 + 150 * 936 + 150;
    if (data.size() != 16 + floats * 4 || !data.startsWith("SKLM") || qFromLittleEndian<quint32>(data.constData() + 4) != 1 ||
        qFromLittleEndian<quint32>(data.constData() + 8) != 468 || qFromLittleEndian<quint32>(data.constData() + 12) != 75) {
        error = QStringLiteral("Own landmark map: not a file this reads.");
        return false;
    }
    qsizetype at = 16;
    bool finite = true;
    const auto number = [&] {
        const float value = qFromLittleEndian<float>(data.constData() + at);
        at += 4;
        finite = finite && std::isfinite(value);
        return value;
    };
    for (auto &point : map.mean) {
        const double x = number();
        point = {x, double(number())};
    }
    const auto take = [&](std::vector<float> &into, size_t count) {
        into.resize(count);
        for (float &value : into)
            value = number();
    };
    take(map.middle, 936);
    take(map.matrix, 150 * 936);
    take(map.constant, 150);
    if (!finite) {
        map = {};
        error = QStringLiteral("Own landmark map: a number in it is not finite.");
        return false;
    }
    map.valid = true;
    return true;
}

inline std::array<QPointF, 75> ownFacePoints(const OwnLandmarkMap &map, const MeshPoints &mesh)
{
    using Complex = std::complex<double>;
    Complex centre, cross;
    for (const QPointF &point : mesh)
        centre += Complex(point.x(), point.y()) / 468.0;
    double spread = 0;
    for (size_t i = 0; i < 468; ++i) {
        cross += (Complex(mesh[i].x(), mesh[i].y()) - centre) * std::conj(map.mean[i]);
        spread += std::norm(map.mean[i]);
    }
    const Complex scale = cross / spread;
    std::array<double, 936> framed;
    for (size_t i = 0; i < 468; ++i) {
        const Complex at = (Complex(mesh[i].x(), mesh[i].y()) - centre) / scale;
        framed[i] = at.real() - double(map.middle[i]);
        framed[468 + i] = at.imag() - double(map.middle[468 + i]);
    }
    std::array<double, 150> out;
    for (size_t row = 0; row < 150; ++row) {
        double sum = map.constant[row];
        const float *weights = &map.matrix[row * 936];
        for (size_t k = 0; k < 936; ++k)
            sum += double(weights[k]) * framed[k];
        out[row] = sum;
    }
    std::array<QPointF, 75> points;
    for (size_t i = 0; i < 75; ++i) {
        const Complex at = Complex(out[i], out[75 + i]) * scale + centre;
        points[i] = QPointF(at.real(), at.imag());
    }
    return points;
}
