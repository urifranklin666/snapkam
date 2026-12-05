// headregressor-check PERSPECTIVE.bin ORTHOGRAPHIC.bin POINTS.json WIDTH HEIGHT [FRAME_SCALE]
// headregressor-check OWNHEADFIT.bin CANDIDE POINTS.json WIDTH HEIGHT   (our own file: its name ends in OwnHeadFit.bin)
// Prints the original's head fit for the first face of a --dump-face-points file.
#include "candide.h"
#include "headregressor.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <cstdio>

int main(int argc, char **argv)
{
    if (argc < 6)
        return 2;
    QFile a(argv[1]), b(argv[2]), c(argv[3]);
    if (!a.open(QIODevice::ReadOnly) || !b.open(QIODevice::ReadOnly) || !c.open(QIODevice::ReadOnly))
        return 2;
    HeadRegressor regressor;
    QString error;
    CandideModel candide;
    const bool own = QString::fromLocal8Bit(argv[1]).endsWith("OwnHeadFit.bin");
    if (own ? !(loadCandide(argv[2], candide, error) && readOwnHeadFit(a.readAll(), candide, regressor, error))
            : !readHeadRegressor(a.readAll(), b.readAll(), regressor, error)) {
        fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }
    QList<QPointF> points;
    for (const auto &point : QJsonDocument::fromJson(c.readAll()).array().at(0).toArray())
        points.append(QPointF(point.toArray().at(0).toDouble(), point.toArray().at(1).toDouble()));
    const RegressedHead head = regressHead(regressor, points, QSize(atoi(argv[4]), atoi(argv[5])), argc > 6 ? atof(argv[6]) : 1);
    if (!head.valid)
        return 1;
    printf("translation %.4f %.4f %.4f\n", head.translation.x(), head.translation.y(), head.translation.z());
    for (auto &row : head.rotation)
        printf("rotation %.4f %.4f %.4f\n", row[0], row[1], row[2]);
    printf("coefficients");
    for (float value : head.coefficients)
        printf(" %.3f", value);
    printf("\n");
    const QList<QVector3D> vertices = head.vertices(regressor);
    printf("vertices 0 %.4f %.4f %.4f | 10 %.4f %.4f %.4f | 53 %.4f %.4f %.4f\n", vertices[0].x(), vertices[0].y(), vertices[0].z(), vertices[10].x(),
           vertices[10].y(), vertices[10].z(), vertices[53].x(), vertices[53].y(), vertices[53].z());
    return 0;
}
