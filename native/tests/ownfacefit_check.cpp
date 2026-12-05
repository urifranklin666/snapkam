// Study tool, not part of bin/test: fits the face basis to dumped tracker points.
//
//   ownfacefit-check BASIS.bin DUMP.txt [WIDTH HEIGHT] [carry]
//
// DUMP.txt is what facetracker-check writes with SNAPCAM_DUMP_MESH: a line a frame, "name x y ... | extras"
// (468 points, then the open blendshape model's 52 scores). Prints the pose, the residual and some
// weights for every frame; "carry" keeps the face from frame to frame as the engine does.
#include "ownexpressions.h"
#include "ownfacefit.h"

#include <QFile>
#include <cmath>
#include <cstdio>

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: ownfacefit-check BASIS.bin DUMP.txt [WIDTH HEIGHT] [carry]\n");
        return 2;
    }
    QFile basisFile(argv[1]), dump(argv[2]);
    OwnFaceBasis basis;
    QString error;
    if (!basisFile.open(QIODevice::ReadOnly) || !readOwnFaceBasis(basisFile.readAll(), basis, error) || !dump.open(QIODevice::ReadOnly)) {
        fprintf(stderr, "%s\n", qPrintable(error.isEmpty() ? QStringLiteral("Could not read the files.") : error));
        return 2;
    }
    const int width = argc > 4 ? atoi(argv[3]) : 1280, height = argc > 4 ? atoi(argv[4]) : 720;
    const bool carry = QByteArray(argv[argc - 1]) == "carry";
    const double focal = 0.5 * width / std::tan(41.0 * M_PI / 180.0);
    OwnFaceState state;
    while (!dump.atEnd()) {
        const QList<QByteArray> parts = dump.readLine().simplified().split(' ');
        const int bar = int(parts.indexOf("|"));
        if (bar != 1 + basis.points * 2)
            continue;
        QList<QPointF> points;
        for (int i = 0; i < basis.points; ++i)
            points.append({parts[1 + i * 2].toDouble(), parts[2 + i * 2].toDouble()});
        QList<float> scores;
        for (int i = bar + 1; i < parts.size() && scores.size() < 52; ++i)
            scores.append(parts[i].toFloat());
        const OwnFaceFit fit = fitOwnFace(basis, points, QSize(width, height), focal, ownExpressionWeights(basis.expressionNames, scores),
                                          carry ? &state : nullptr);
        if (!fit.valid) {
            printf("%s no fit\n", parts[0].constData());
            continue;
        }
        const int jaw = basis.expressionIndex("JawOpen"), blink = basis.expressionIndex("EyeBlinkLeft");
        double identity = 0;
        for (float value : fit.identity)
            identity += double(value) * value / fit.identity.size();
        printf("%s residual %.3f t %.3f %.3f %.3f r %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f jaw %.3f blink %.3f identity %.3f\n",
               parts[0].constData(), fit.residual, fit.translation[0], fit.translation[1], fit.translation[2], fit.rotation[0], fit.rotation[1],
               fit.rotation[2], fit.rotation[3], fit.rotation[4], fit.rotation[5], fit.rotation[6], fit.rotation[7], fit.rotation[8],
               jaw >= 0 ? fit.weights[size_t(jaw)] : 0, blink >= 0 ? fit.weights[size_t(blink)] : 0, std::sqrt(identity));
    }
    return 0;
}
