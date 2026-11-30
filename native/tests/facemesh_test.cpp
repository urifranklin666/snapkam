#include "facemesh.h"
#include "facewarp.h"
#include <QTemporaryFile>

int main()
{
    QTemporaryFile topology;
    if (!topology.open() || topology.write("1 2 3\n1 3 4\n") != 12 || !topology.flush())
        qFatal("Could not create triangle fixture");
    QList<Triangle> triangles;
    if (!readFaceTriangles(topology.fileName(), triangles)
        || triangles != QList<Triangle> { { 0, 1, 2 }, { 0, 2, 3 } })
        qFatal("Incorrect one-based face indices");
    topology.write("1 2 76\n");
    topology.flush();
    if (readFaceTriangles(topology.fileName(), triangles) || triangles.size() != 2)
        qFatal("Invalid topology replaced the loaded triangles");

    FacePoints points { };
    points[0] = { 1, 1 };
    points[1] = { 5, 1 };
    points[2] = { 5, 5 };
    points[3] = { 1, 5 };
    QImage frame(6, 6, QImage::Format_RGBA8888);
    frame.fill(QColor(200, 100, 50, 75));
    FaceLayer layer;
    layer.opacity = 0.5;
    layer.texture = QImage(1, 1, QImage::Format_RGBA8888);
    layer.texture.fill(Qt::black);
    auto output = frame;
    drawFaceLayer(output, points, layer, triangles);
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 6; ++x) {
            const auto expected
                = x >= 1 && x < 5 && y >= 1 && y < 5 ? QColor(100, 50, 25, 75) : frame.pixelColor(x, y);
            if (output.pixelColor(x, y) != expected)
                qFatal("Face coverage, shared edge, alpha or opacity mismatch");
        }
    layer.mask = layer.texture;
    output = frame;
    drawFaceLayer(output, points, layer, triangles);
    if (output != frame)
        qFatal("Zero mask changed the frame");

    layer.blend = FaceLayer::Blend::Camera;
    layer.mask.fill(Qt::white);
    layer.opacity = 1;
    auto camera = frame;
    camera.setPixelColor(2, 3, QColor(1, 2, 3, 255));
    drawFaceLayer(output, points, layer, triangles, camera);
    if (output.pixelColor(2, 3) != QColor(1, 2, 3, 75) || output.pixelColor(3, 2) != frame.pixelColor(3, 2))
        qFatal("Original camera lookup lost pixel alignment");

    layer.blend = FaceLayer::Blend::Retouch;
    layer.texture = QImage(512, 512, QImage::Format_RGBA8888);
    layer.texture.fill(Qt::white);
    layer.mask.fill(Qt::green);
    layer.whitenTeeth = 1;
    output = frame;
    drawFaceLayer(output, points, layer, triangles);
    if (output.pixelColor(2, 3) != QColor(255, 255, 255, 75)
        || output.pixelColor(0, 3) != frame.pixelColor(0, 3))
        qFatal("Tooth mask or whitening lookup failed");

    // Ten pixels per centimeter. At half radius, coefficient 2 samples
    // halfway back to the center, while 0.5 samples sqrt(2) times as far.
    FacePoints first { }, second { };
    first[36] = first[39] = { 8, 10 };
    first[42] = first[45] = { 70.8, 10 };
    first[29] = { 20, 10 };
    second = first;
    second[29] = { 60, 10 };
    QImage gradient(84, 21, QImage::Format_RGBA8888);
    for (int y = 0; y < gradient.height(); ++y)
        for (int x = 0; x < gradient.width(); ++x)
            gradient.setPixelColor(x, y, QColor(2 * x, y, x + y, (x + y) % 255));
    const auto nose = LiquifyPoint::Anchor::Nose;
    output = gradient;
    applyFaceWarps(output, { first }, { { { 1, nose, 2, 2 }, { 0, nose, 0, 2 }, { 0, nose, 2, 1 } }, { } });
    if (output != gradient)
        qFatal("Inactive warp modified the frame");
    applyFaceWarps(output, { first, second }, { { { 0, nose, 2, 2 }, { 1, nose, 2, 0.5f } }, { } });
    if (output.pixelColor(30, 10) != QColor(50, 10, 35, 40)
        || output.pixelColor(70, 10) != QColor(148, 10, 84, 80)
        || output.pixelColor(20, 10) != gradient.pixelColor(20, 10)
        || output.pixelColor(40, 10) != gradient.pixelColor(40, 10)
        || output.pixelColor(83, 10) != gradient.pixelColor(83, 10))
        qFatal("Incorrect radial warp, slot, boundary, or destination alpha");

    FaceWarpSettings stretch;
    stretch.stretch[1].append({29, {0.1, 0}});
    output = gradient;
    applyFaceWarps(output, {first}, stretch);
    if (output != gradient)
        qFatal("Stretch applied to the wrong face");
    applyFaceWarps(output, {first, second}, stretch);
    if (output.pixelColor(60, 10) != QColor(115, 10, 67, 70) ||
        output.pixelColor(0, 0) != gradient.pixelColor(0, 0))
        qFatal("Stretch lost orientation, falloff or alpha");
}
