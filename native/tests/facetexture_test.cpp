#include "../src/facetexture.h"

#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

// 68 points whose box is 40 wide and 40 high about (100, 100), eyes level or turned by `turn`.
static QList<QPointF> face(double turn)
{
    QList<QPointF> points;
    const double cosine = std::cos(turn), sine = std::sin(turn);
    for (int i = 0; i < 68; ++i) {
        double x = (i % 2 ? 20 : -20), y = (i % 4 < 2 ? 20 : -20);
        if (i >= 36 && i <= 41)
            x = -10, y = -5; // left eye
        if (i >= 42 && i <= 47)
            x = 10, y = -5; // right eye
        points.append(QPointF(100 + x * cosine - y * sine, 100 + x * sine + y * cosine));
    }
    return points;
}

int main()
{
    // A picture whose red is its column and green its row.
    QImage camera(200, 200, QImage::Format_RGB888);
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 200; ++x)
            camera.setPixel(x, y, qRgb(x, y, 0));
    facetexture::Settings plain;
    plain.side = plain.above = plain.below = 0;
    plain.size = 40;
    const QImage box = facetexture::cut(camera, face(0), plain);
    check(box.size() == QSize(40, 40), "the cut has the size asked for");
    check(std::abs(qRed(box.pixel(0, 0)) - 80) <= 1 && std::abs(qGreen(box.pixel(0, 0)) - 80) <= 1 && std::abs(qRed(box.pixel(39, 39)) - 119) <= 1,
          "without margins the cut is the points' box");
    facetexture::Settings wide = plain;
    wide.side = 0.5, wide.above = 1.0;
    const QImage more = facetexture::cut(camera, face(0), wide);
    check(std::abs(qRed(more.pixel(0, 39)) - 60) <= 1 && std::abs(qGreen(more.pixel(0, 0)) - 41) <= 1 && std::abs(qGreen(more.pixel(0, 39)) - 119) <= 1,
          "margins are parts of the box, to the sides and above");
    facetexture::Settings scaled = plain;
    scaled.scaleX = scaled.scaleY = 2;
    const QImage near = facetexture::cut(camera, face(0), scaled);
    check(std::abs(qRed(near.pixel(0, 0)) - 90) <= 1 && std::abs(qRed(near.pixel(39, 0)) - 110) <= 1, "a scale of two shows the middle half");
    // Turned a quarter: the face's "across" runs down the picture.
    const QImage turned = facetexture::cut(camera, face(M_PI / 2), plain);
    check(std::abs(qGreen(turned.pixel(0, 20)) - 80) <= 1 && std::abs(qGreen(turned.pixel(39, 20)) - 119) <= 1, "the cut turns with the eye line");
    check(facetexture::cut(camera, {}, plain).isNull(), "no face, no cut");
    if (failures)
        return 1;
    printf("face texture tests passed\n");
    return 0;
}
