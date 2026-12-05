// The readers of our own head fit and landmark map (headregressor.h, ownlandmarks.h), on made-up files.
#include "candide.h"
#include "headregressor.h"
#include "ownlandmarks.h"

#include <QtEndian>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
void check(bool ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "own head fit test failed: %s\n", what);
        exit(1);
    }
}
void put(QByteArray &data, float value)
{
    char bytes[4];
    qToLittleEndian(value, bytes);
    data.append(bytes, 4);
}
void put32(QByteArray &data, quint32 value)
{
    char bytes[4];
    qToLittleEndian(value, bytes);
    data.append(bytes, 4);
}
void put16(QByteArray &data, quint16 value)
{
    char bytes[2];
    qToLittleEndian(value, bytes);
    data.append(bytes, 2);
}
} // namespace

int main()
{
    // A Candide model of the right size: vertex v at (v, 2v, 3v) / 100, unit k moving vertex k.
    CandideModel candide;
    for (int v = 0; v < 115; ++v)
        candide.vertices.append(QVector3D(v, 2 * v, 3 * v) / 100);
    for (int k = 0; k < 14; ++k)
        candide.animation.append({QStringLiteral("a"), {{k, QVector3D(1, 0, 0)}}, -1, 1});
    for (int k = 0; k < 11; ++k)
        candide.shape.append({QStringLiteral("s"), {{20 + k, QVector3D(0, 1, 0)}}, -1, 1});

    // A head fit file: two hidden units, a network that answers its constants only.
    const quint32 hidden = 2;
    QByteArray file("SKHF");
    put32(file, 1), put32(file, hidden), put(file, 0.81f);
    for (int i = 0; i < 68; ++i)
        put(file, float(i % 17) / 17 - 0.5f), put(file, float(i / 17) / 4 - 0.5f);
    for (int i = 0; i < 68; ++i) {
        put16(file, quint16(i)), put16(file, quint16(i + 1)), put16(file, 0);
        put(file, 0.5f), put(file, 0.5f), put(file, 0.f);
    }
    for (int i = 0; i < 68; ++i)
        put(file, 1.f / 68);
    for (quint32 i = 0; i < 139 * hidden + hidden + hidden * 28; ++i)
        put(file, 0.f);
    for (int j = 0; j < 28; ++j)
        put(file, j == 27 ? 0.19f : j == 11 ? 0.5f : 0.f); // the distance term, and the merged EyesClosed weight
    HeadRegressor regressor;
    QString error;
    check(readOwnHeadFit(file, candide, regressor, error), qPrintable(error));
    check(regressor.hidden == 2 && regressor.w1.size() == 139 * 2 && regressor.b2.size() == 28, "the network's sizes");
    // The model: y and z turned over; landmark 3 half way between vertices 3 and 4.
    check(std::abs(regressor.mean115[5 * 3 + 1] + 0.10f) < 1e-6f && std::abs(regressor.mean115[5 * 3 + 2] + 0.15f) < 1e-6f, "the model's axes");
    check(std::abs(regressor.mean68[3 * 3] - 0.035f) < 1e-6f, "a landmark's place on the model");
    // Move 11 is both EyesClosed units (vertices 11 and 12); move 12 the fourteenth; move 13 the first shape unit, y turned over.
    check(regressor.basis115[(11 * 115 + 11) * 3] == 1 && regressor.basis115[(11 * 115 + 12) * 3] == 1, "EyesClosed as one");
    check(regressor.basis115[(12 * 115 + 13) * 3] == 1 && regressor.basis115[(13 * 115 + 20) * 3 + 1] == -1, "the units' order");
    QList<QPointF> landmarks;
    for (int i = 0; i < 68; ++i)
        landmarks.append(QPointF(600 + 200 * regressor.frameShape[size_t(i)].x(), 400 + 200 * regressor.frameShape[size_t(i)].y()));
    const RegressedHead head = regressHead(regressor, landmarks, QSize(1280, 720));
    // The distance: the focal length in the landmarks' frame over (0.19 + 0.81), in front of the camera.
    const double focal = 0.5 * 1280 / std::tan(41.0 * M_PI / 180);
    check(head.valid && std::abs(head.translation.z() + focal / 200) < 1e-3, "the distance from the network's answer");
    check(std::abs(head.coefficients[11] - 0.5f) < 1e-6f && std::abs(head.vertices(regressor)[11].x() - 0.61f) < 1e-5f, "the fitted model");
    file.chop(4);
    check(!readOwnHeadFit(file, candide, regressor, error), "a short file is refused");

    // A landmark map whose point i is mesh point i: it must give that point back under any turn, size and place.
    QByteArray mapFile("SKLM");
    put32(mapFile, 1), put32(mapFile, 468), put32(mapFile, 75);
    MeshPoints base;
    double cx = 0, cy = 0;
    for (int i = 0; i < 468; ++i) {
        base[size_t(i)] = QPointF(std::cos(i * 0.7) * (1 + i % 5), std::sin(i * 1.3) * (1 + i % 3));
        cx += base[size_t(i)].x() / 468, cy += base[size_t(i)].y() / 468;
    }
    for (int i = 0; i < 468; ++i)
        put(mapFile, float(base[size_t(i)].x() - cx)), put(mapFile, float(base[size_t(i)].y() - cy));
    for (int i = 0; i < 936; ++i)
        put(mapFile, 0.f);
    for (int row = 0; row < 150; ++row)
        for (int k = 0; k < 936; ++k)
            put(mapFile, (row < 75 ? k == row : k == 468 + row - 75) ? 1.f : 0.f);
    for (int i = 0; i < 150; ++i)
        put(mapFile, 0.f);
    OwnLandmarkMap map;
    check(readOwnLandmarkMap(mapFile, map, error), qPrintable(error));
    MeshPoints moved;
    for (int i = 0; i < 468; ++i) {
        const double x = base[size_t(i)].x(), y = base[size_t(i)].y(), c = std::cos(0.6), s = std::sin(0.6);
        moved[size_t(i)] = QPointF(300 + 40 * (c * x - s * y), 200 + 40 * (s * x + c * y));
    }
    const auto points = ownFacePoints(map, moved);
    for (int i = 0; i < 75; ++i)
        check(std::hypot(points[size_t(i)].x() - moved[size_t(i)].x(), points[size_t(i)].y() - moved[size_t(i)].y()) < 1e-3, "the map follows the mesh");
    mapFile[4] = 2;
    check(!readOwnLandmarkMap(mapFile, map, error), "another version is refused");
    printf("own head fit test passed\n");
    return 0;
}
