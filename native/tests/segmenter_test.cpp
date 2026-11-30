#include "segmenter.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}

// Stand-in helpers that speak the tools/segment.py --serve protocol.
static const char invertRed[] =
    "import sys\n"
    "o, i = sys.stdout.buffer, sys.stdin.buffer\n"
    "o.write(b'4 2\\n'); o.flush()\n"
    "while True:\n"
    "    f = i.read(24)\n"
    "    if len(f) < 24: break\n"
    "    o.write(bytes(255 - f[n * 3] for n in range(8))); o.flush()\n";
static const char silent[] =
    "import sys\n"
    "sys.stdout.buffer.write(b'4 2\\n'); sys.stdout.buffer.flush()\n"
    "sys.stdin.buffer.read()\n";

static bool waitReady(Segmenter &segmenter, const QImage &frame, QImage &mask)
{
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < 10000) {
        mask = segmenter.segment(frame, 2000);
        if (!mask.isNull() || !segmenter.problem().isEmpty())
            return !mask.isNull();
        QThread::msleep(20);
    }
    return false;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QImage frame(4, 2, QImage::Format_RGB888);
    frame.fill(QColor(200, 10, 10));
    {
        Segmenter segmenter;
        check(segmenter.segment(frame, 0).isNull() && !segmenter.started(), "no mask before the helper starts");
        segmenter.start("python3", {"-c", invertRed});
        QImage mask;
        check(waitReady(segmenter, frame, mask), "a mask arrives");
        check(mask.width() == 640 && mask.format() == QImage::Format_Grayscale8, "the mask is 640 wide, in the frame's shape");
        check(!mask.isNull() && mask.constScanLine(mask.height() / 2)[320] == 55, "the mask holds the helper's answer");
        frame.fill(QColor(0, 10, 10));
        mask = segmenter.segment(frame, 2000);
        check(!mask.isNull() && mask.constScanLine(mask.height() / 2)[320] == 255, "the answer belongs to the frame just given");
        check(segmenter.count() >= 2 && segmenter.problem().isEmpty(), "masks are counted and nothing failed");
    }
    {
        Segmenter segmenter;
        segmenter.start("python3", {"-c", "import sys; sys.exit(3)"});
        QImage mask;
        check(!waitReady(segmenter, frame, mask) && !segmenter.problem().isEmpty(), "a helper that exits is reported");
    }
    {
        // A helper that never answers must not hold a frame longer than asked, nor block the exit.
        Segmenter segmenter;
        segmenter.start("python3", {"-c", silent});
        QElapsedTimer clock;
        QImage mask;
        for (int i = 0; i < 100 && segmenter.problem().isEmpty(); ++i) {
            clock.restart();
            mask = segmenter.segment(frame, 30);
            check(clock.elapsed() < 500, "a frame waits no longer than asked");
            QThread::msleep(20);
            if (i == 20)
                break;
        }
        check(mask.isNull(), "no mask from a silent helper");
        clock.restart();
    }
    {
        // Where to look next: the person's box, grown, inside the frame.
        QImage nobody(16, 8, QImage::Format_Grayscale8);
        nobody.fill(Qt::black);
        check(Segmenter::nextRegion(nobody, QRectF(0, 0, 1, 1)).isEmpty(), "nobody in view looks at the whole frame");
        QImage person = nobody;
        for (int y = 2; y < 6; ++y)
            for (int x = 6; x < 10; ++x)
                person.scanLine(y)[x] = 255; // a box 0.25 wide and 0.5 high about the middle
        const QRectF next = Segmenter::nextRegion(person, QRectF(0, 0, 1, 1));
        check(std::abs(next.width() - 0.5 * 5 / 3) < 1e-9 && std::abs(next.center().x() - 0.5) < 1e-9 &&
                  std::abs(next.center().y() - 0.5) < 1e-9,
              "a person's box is grown by a third on each side");
        QImage corner = nobody;
        corner.scanLine(0)[0] = 255;
        const QRectF kept = Segmenter::nextRegion(corner, QRectF(0, 0, 1, 1));
        check(kept.left() >= 0 && kept.top() >= 0 && std::abs(kept.width() - 0.25) < 1e-9, "the part stays inside the frame and is not tiny");
        QImage everywhere = nobody;
        everywhere.fill(Qt::white);
        check(Segmenter::nextRegion(everywhere, QRectF(0, 0, 1, 1)).isEmpty(), "a person filling the frame needs no closer look");
        // A mask of a part is placed back in the frame.
        const QRectF inner = Segmenter::nextRegion(person, QRectF(0.5, 0.5, 0.5, 0.5));
        check(std::abs(inner.center().x() - 0.75) < 1e-9 && std::abs(inner.center().y() - 0.75) < 1e-9, "boxes of a part are in frame fractions");
    }
    {
        // With a person found, the helper is sent the part around them: the
        // mask gets finer than the helper's 16x8 picture of the whole frame.
        static const char bright[] =
            "import sys\n"
            "o, i = sys.stdout.buffer, sys.stdin.buffer\n"
            "o.write(b'16 8\\n'); o.flush()\n"
            "while True:\n"
            "    f = i.read(384)\n"
            "    if len(f) < 384: break\n"
            "    o.write(bytes(255 if f[n * 3] > 128 else 0 for n in range(128))); o.flush()\n";
        Segmenter segmenter;
        segmenter.start("python3", {"-c", bright});
        QImage scene(640, 320, QImage::Format_RGB888);
        scene.fill(Qt::black);
        for (int y = 120; y < 200; ++y)
            for (int x = 280; x < 360; ++x)
                scene.setPixelColor(x, y, Qt::white); // a "person" 80 wide: two helper pixels of the whole frame
        QImage mask;
        check(waitReady(segmenter, scene, mask), "a mask of the scene arrives");
        for (int i = 0; i < 4; ++i)
            mask = segmenter.segment(scene, 2000);
        check(mask.size() == QSize(640, 320), "the mask keeps the frame's shape");
        const auto at = [&](int x, int y) { return int(mask.constScanLine(y)[x]); };
        check(at(320, 160) > 200 && at(100, 160) < 30 && at(320, 40) < 30, "the person is white and the rest black");
        // 15 pixels either side of the person's edge at 280. A whole-frame look has 40 frame
        // pixels per helper pixel and would blur across both.
        check(at(265, 160) < 60 && at(295, 160) > 200, "the edge is finer than the helper's picture of the whole frame");
    }
    if (failures == 0)
        printf("segmenter tests passed\n");
    return failures ? 1 : 0;
}
