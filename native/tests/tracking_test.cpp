#include "lensrenderer.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPainter>
#include <cstdio>

struct WingPixels {
    int count = 0;
    double center = 0;
};

static WingPixels measure(const QImage &frame, int left, int right)
{
    WingPixels pixels;
    for (int y = 0; y < frame.height(); ++y) {
        const auto *row = frame.constScanLine(y);
        for (int x = left; x < right; ++x) {
            const auto *rgb = row + x * 4;
            if (rgb[2] > rgb[1] + 25 && rgb[2] > rgb[0] + 12) {
                ++pixels.count;
                pixels.center += x;
            }
        }
    }
    if (pixels.count)
        pixels.center /= pixels.count;
    return pixels;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc != 3)
        qFatal("Expected the Butterfly Cheeks archive and the 640x480 portrait fixture");
    const QImage source(argv[2]);
    if (source.size() != QSize(640, 480))
        qFatal("Expected the uncropped 640x480 camera frame");
    const auto portrait
        = prepareCameraFrame(source, { 640, 360 }, true).convertToFormat(QImage::Format_Grayscale8);
    LensRenderer renderer;
    QImage detail(1280, 720, QImage::Format_RGBA8888);
    for (int y = 0; y < detail.height(); ++y)
        for (int x = 0; x < detail.width(); ++x)
            detail.setPixel(x, y, (x % 2) ? qRgb(255, 255, 255) : qRgb(0, 0, 0));
    if (renderer.render(detail, 0) != detail)
        qFatal("Default rendering lost native 720p pixel detail");
    QString error;
    if (!renderer.loadArchive(argv[1], error, { }, { }) || !renderer.faceStatus.isEmpty())
        qFatal("Tracking setup failed: %s %s", qPrintable(error), qPrintable(renderer.faceStatus));

    QImage gray(640, 360, QImage::Format_RGBA8888);
    gray.fill(QColor(128, 128, 128));
    QImage input;
    double startX = 0;
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i <= 16; ++i) {
        input = gray;
        QPainter painter(&input);
        painter.drawImage(2 * i, 0, portrait);
        painter.end();
        const auto frame = renderer.render(input, 0.25);
        if (frame.size() != QSize(1280, 720))
            qFatal("Expected a 720p frame with the Lens enabled");
        const auto pixels = measure(frame, 0, frame.width());
        if (pixels.count < 200)
            qFatal("Lost the face on translated portrait frame %d", i);
        if (i == 0)
            startX = pixels.center;
        if (i == 16 && std::abs((pixels.center - startX) - 64) > 10)
            qFatal("Wings did not follow the translated portrait");
    }
    std::printf("Tracked a 32-pixel translation across 17 frames in %lld ms\n", timer.elapsed());

    renderer.resetTracking();
    input = gray;
    QPainter painter(&input);
    painter.drawImage(QRect(0, 66, 320, 180), portrait);
    painter.drawImage(QRect(320, 50, 320, 180), portrait);
    painter.end();
    auto frame = renderer.render(input, 0.25);
    if (measure(frame, 0, 640).count < 320 || measure(frame, 640, 1280).count < 320)
        qFatal("Expected butterfly pixels on both faces");
    for (int i = 0; i < 4; ++i)
        frame = renderer.render(gray, 0.25);
    if (measure(frame, 0, frame.width()).count != 0)
        qFatal("Face effects persisted after both subjects left");
    std::puts("Both face slots and face disappearance passed");
}
