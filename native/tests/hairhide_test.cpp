#include "hairhide.h"
#include "facepointmask.h"

#include <QColor>

// Hair hiding without a camera: the fill, the skull, and the whole step on a made-up picture.
static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        qWarning("FAIL %s", what);
    }
}

int main()
{
    // The fill: a red left half and a blue right half with a hole in the middle. Known points
    // keep their colour; the hole takes colour from both sides, redder on the left.
    hairhide::Plane plane(32, 16);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 32; ++x) {
            const size_t i = plane.at(x, y);
            plane.r[i] = x < 16 ? 200 : 0;
            plane.b[i] = x < 16 ? 0 : 200;
            plane.w[i] = x >= 10 && x < 22 ? 0 : 1;
        }
    hairhide::pushPull(plane);
    check(std::abs(plane.r[plane.at(2, 8)] - 200) < 1 && std::abs(plane.b[plane.at(30, 8)] - 200) < 1, "known points keep their colour");
    check(plane.r[plane.at(11, 8)] > plane.r[plane.at(20, 8)] && plane.b[plane.at(20, 8)] > plane.b[plane.at(11, 8)],
          "a hole is filled from both sides, nearer colours counting more");
    check(plane.r[plane.at(15, 8)] + plane.b[plane.at(15, 8)] > 120, "the middle of the hole is not left dark");

    // The skull: above the eyes, on the side away from the chin, and turning with the face.
    QList<QPointF> face(68, QPointF(100, 140));
    for (int i = 36; i < 42; ++i)
        face[i] = QPointF(80, 100);
    for (int i = 42; i < 48; ++i)
        face[i] = QPointF(120, 100);
    face[8] = QPointF(100, 150);
    const auto skull = hairhide::skullOf(face);
    check(skull.valid && std::abs(skull.centre.x() - 100) < 0.01 && skull.centre.y() < 100, "the skull's middle is above the eyes");
    check(skull.inside(QPointF(100, 100 - 60)) > 0.9 && skull.inside(QPointF(100, 100 - 80)) == 0, "it reaches some 1.85 eye distances up");
    check(skull.inside(QPointF(100 + 45, 90)) > 0 && skull.inside(QPointF(100 + 60, 90)) == 0, "and about 1.25 eye distances to each side");
    QList<QPointF> turned = face;
    for (QPointF &point : turned)
        point = QPointF(point.y(), -point.x()) + QPointF(0, 300); // a quarter turn
    const auto lying = hairhide::skullOf(turned);
    check(lying.valid && std::abs(std::abs(lying.up.x()) - 1) < 0.01, "a face on its side has its skull to the side");
    check(!hairhide::skullOf({}).valid, "no points, no skull");

    // The whole step: a grey wall, a skin-coloured face, brown hair above it and beside the head.
    QImage frame(320, 240, QImage::Format_RGB888);
    frame.fill(QColor(120, 120, 120));
    QImage hair(320, 240, QImage::Format_Grayscale8);
    hair.fill(0);
    QList<QPointF> points(68, QPointF(160, 170));
    for (int i = 36; i < 42; ++i)
        points[i] = QPointF(140, 130);
    for (int i = 42; i < 48; ++i)
        points[i] = QPointF(180, 130);
    points[8] = QPointF(160, 190);
    for (int i : {27, 28, 29})
        points[i] = QPointF(160, 135 + (i - 27) * 5);
    points[2] = QPointF(125, 150), points[31] = QPointF(150, 160), points[14] = QPointF(195, 150), points[35] = QPointF(170, 160);
    for (int y = 0; y < 240; ++y)
        for (int x = 0; x < 320; ++x) {
            const bool head = (x - 160) * (x - 160) / 2500.0 + (y - 140) * (y - 140) / 3600.0 < 1;
            const bool hairy = (y < 110 && (x - 160) * (x - 160) / 4900.0 + (y - 110) * (y - 110) / 4900.0 < 1) || (x > 215 && x < 240 && y > 60 && y < 200);
            if (hairy) {
                frame.setPixelColor(x, y, QColor(70, 40, 20));
                hair.setPixelColor(x, y, QColor(255, 255, 255));
            } else if (head) {
                frame.setPixelColor(x, y, QColor(220, 170, 140));
            }
        }
    const QImage bald = hideHair(frame, hair, {points});
    check(bald.size() == frame.size() && bald.format() == frame.format(), "the picture keeps its size and format");
    const QColor scalp = bald.pixelColor(160, 85), beside = bald.pixelColor(228, 130), wall = bald.pixelColor(20, 20), cheek = bald.pixelColor(160, 160);
    check(scalp.red() > 150 && scalp.red() > scalp.blue() + 30, "hair over the skull becomes skin");
    check(std::abs(beside.red() - 120) < 30 && std::abs(beside.blue() - 120) < 30, "hair beside the head becomes what is around it");
    check(wall == QColor(120, 120, 120) && cheek == QColor(220, 170, 140), "what is not hair stays as it was");
    const QImage plain = hideHair(frame, hair, {});
    check(plain.pixelColor(160, 85).red() < 200 && plain.pixelColor(160, 85) != frame.pixelColor(160, 85),
          "without a face the hair is still painted over, from its surroundings");
    QImage none(320, 240, QImage::Format_Grayscale8);
    none.fill(0);
    check(hideHair(frame, none, {points}) == frame && hideHair(frame, {}, {points}) == frame, "no hair marked, or no mask: the picture as it came");
    {
        // A face mask from points: a face about 100 wide in the middle of a 400 by 600 frame.
        QList<QPointF> face(68);
        for (int i = 0; i <= 16; ++i) // the jaw: a half circle below the eye line
            face[i] = QPointF(200 - 60 * std::cos(M_PI * i / 16), 300 + 90 * std::sin(M_PI * i / 16));
        for (int i = 17; i <= 26; ++i) // the brows
            face[i] = QPointF(150 + (i - 17) * 100.0 / 9, 280);
        for (int i = 36; i < 42; ++i)
            face[i] = QPointF(175, 300);
        for (int i = 42; i < 48; ++i)
            face[i] = QPointF(225, 300);
        const QImage mask = faceMaskFromPoints({face}, QSize(400, 600));
        check(mask.size() == QSize(400, 600), "the face mask has the frame's size");
        check(qGray(mask.pixel(200, 340)) > 240 && qGray(mask.pixel(200, 260)) > 240, "white on the cheeks and the forehead");
        check(qGray(mask.pixel(200, 200)) < 15 && qGray(mask.pixel(40, 340)) < 15 && qGray(mask.pixel(200, 450)) < 15,
              "black above the forehead, beside the face and below the chin");
        check(qGray(faceMaskFromPoints({}, QSize(400, 600)).pixel(200, 340)) == 0, "no face, an empty mask");
    }
    if (failures)
        return 1;
    qInfo("hair hiding tests passed");
    return 0;
}
