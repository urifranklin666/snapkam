#include "facewarp.h"
#include "headpose.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <cmath>

namespace {
QPointF point(const QJsonValue &value)
{
    const auto xy = value.toArray();
    return { xy.at(0).toDouble(), xy.at(1).toDouble() };
}
}

void checkWarpReferences(FaceWarpSettings settings)
{
    QFile file(QCoreApplication::applicationDirPath() + "/../tests/fixtures/butterfly-warp.json");
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Missing original-renderer measurements");
    const auto fixture = QJsonDocument::fromJson(file.readAll()).object();
    const auto size = point(fixture["frame"]);
    QImage chart(QSize(size.x(), size.y()), QImage::Format_RGBA8888);
    for (int y = 0; y < chart.height(); ++y)
        for (int x = 0; x < chart.width(); ++x)
            chart.setPixelColor(x, y, QColor(8 * (x % 32), 8 * (y % 32), 0, 175));
    const auto origin = point(fixture["sampleOrigin"]).toPoint();
    const int spacing = fixture["sampleSpacing"].toInt();
    settings.liquify.clear(); // The captured vertex offsets are upstream of fragment-stage liquify.
    const auto captures = fixture["captures"].toArray();
    if (captures.size() != 2 || spacing <= 0)
        qFatal("Invalid capture fixture");
    for (const auto &entry : captures) {
        const auto capture = entry.toObject();
        const auto landmarks = capture["landmarksPx"].toArray();
        if (landmarks.size() != 68)
            qFatal("Incorrect captured landmark count");
        FacePoints face { };
        for (int i = 0; i < landmarks.size(); ++i)
            face[i] = point(landmarks[i]);
        auto image = chart;
        applyFaceWarps(image, { face }, settings);
        double error = 0, unwarped = 0;
        int count = 0, y = origin.y();
        for (const auto &row : capture["backwardShiftHundredthsPx"].toArray()) {
            int x = origin.x();
            for (const auto &shift : row.toArray()) {
                const auto actual = image.pixelColor(x, y), before = chart.pixelColor(x, y);
                const QPointF sample(actual.red() - before.red(), actual.green() - before.green());
                const auto target = point(shift) / 100;
                const auto difference = sample / 8 - target;
                error += QPointF::dotProduct(difference, difference);
                unwarped += QPointF::dotProduct(target, target);
                ++count;
                x += spacing;
            }
            y += spacing;
        }
        const auto pose = estimateHeadPose(face, chart.size());
        if (!pose || count != 132 || std::sqrt(error / unwarped) > .72)
            qFatal("Face stretch diverged from the captured GPU field");
        const auto roots = fixture["localRootsCm"].toArray();
        const auto expected = capture["rootPixels"].toArray();
        double rootError = 0;
        if (roots.size() != 3 || expected.size() != 3)
            qFatal("Missing captured head attachments");
        for (int i = 0; i < roots.size(); ++i) {
            const auto xyz = roots[i].toArray();
            const auto p = pose->project(
                { float(xyz[0].toDouble()), float(xyz[1].toDouble()), float(xyz[2].toDouble()) });
            const auto delta = p.toPointF() - point(expected[i]);
            rootError += std::hypot(delta.x(), delta.y());
        }
        qInfo("Reference call %d: stretch RMS %.3f px (unwarped %.3f), mean root error %.2f px",
            capture["vertexUploadCall"].toInt(), std::sqrt(error / count), std::sqrt(unwarped / count),
            rootError / 3);
        if (rootError / 3 > 3.8)
            qFatal("Butterfly head attachment projections diverged");
    }
}
