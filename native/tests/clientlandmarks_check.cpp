// clientlandmarks-check FaceRegressor.bin PICTURE START.json [PASSES]
// Prints the client's 68 landmarks for a picture, starting from the first face of a --dump-face-points file.
#include "clientlandmarks.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <cstdio>

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    QFile a(argv[1]), c(argv[3]);
    QImage picture(argv[2]);
    if (!a.open(QIODevice::ReadOnly) || !c.open(QIODevice::ReadOnly) || picture.isNull())
        return 2;
    ClientLandmarks landmarks;
    QString error;
    if (!readClientLandmarks(a.readAll(), landmarks, error)) {
        fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }
    std::array<QPointF, 68> points;
    const QJsonArray start = QJsonDocument::fromJson(c.readAll()).array().at(0).toArray();
    for (int i = 0; i < 68; ++i)
        points[size_t(i)] = QPointF(start.at(i).toArray().at(0).toDouble(), start.at(i).toArray().at(1).toDouble());
    const QImage gray = clientGray(picture);
    double confidence = 0;
    QElapsedTimer timer;
    timer.start();
    const int passes = argc > 4 ? atoi(argv[4]) : 1;
    for (int pass = 0; pass < passes; ++pass)
        if (!clientLandmarkStep(landmarks, gray, clientShape(landmarks, points), points, confidence, error)) {
            fprintf(stderr, "%s\n", qPrintable(error));
            return 1;
        }
    fprintf(stderr, "confidence %.4f, %.1f ms a pass\n", confidence, timer.elapsed() / double(passes));
    printf("[[");
    for (int i = 0; i < 68; ++i)
        printf("%s[%.4f,%.4f]", i ? "," : "", points[size_t(i)].x(), points[size_t(i)].y());
    printf("]]\n");
    return 0;
}
