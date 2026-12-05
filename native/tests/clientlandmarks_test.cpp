#include "clientlandmarks.h"

#include <cstdio>
#include <cstdlib>

static void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "client landmarks test failed: %s\n", what);
        exit(1);
    }
}

int main()
{
    // A made-up mean shape, and the same shape turned, scaled and moved in the picture.
    ClientLandmarks landmarks;
    std::array<QPointF, 68> seen;
    const double a = 150 * std::cos(0.2), b = 150 * std::sin(0.2);
    for (int i = 0; i < 68; ++i) {
        const double angle = i * 0.41, reach = 0.15 + 0.3 * ((i * 5) % 9) / 9.0;
        landmarks.mean[size_t(i)] = QPointF(reach * std::cos(angle), reach * 0.7 * std::sin(angle));
        const QPointF p = landmarks.mean[size_t(i)];
        seen[size_t(i)] = QPointF(a * p.x() - b * p.y() + 400, b * p.x() + a * p.y() + 300);
    }
    const ClientShape shape = clientShape(landmarks, seen);
    check(std::abs(shape.a - a) < 1e-6 && std::abs(shape.b - b) < 1e-6 && std::abs(shape.tx - 400) < 1e-6 && std::abs(shape.ty - 300) < 1e-6,
          "the frame is the similarity that lays the mean shape over the points");
    bool back = true;
    for (int i = 0; i < 68; ++i) {
        const QPointF local = shape.local[size_t(i)] - landmarks.mean[size_t(i)], again = clientlandmarks::toPicture(shape, shape.local[size_t(i)]) - seen[size_t(i)];
        back = back && std::abs(local.x()) < 1e-9 && std::abs(local.y()) < 1e-9 && std::abs(again.x()) < 1e-9 && std::abs(again.y()) < 1e-9;
    }
    check(back, "the points in their frame are the mean shape, and come back to the picture");

    // The forehead points follow the face: moved and turned with it.
    const auto forehead = clientForehead(seen);
    std::array<QPointF, 68> moved;
    for (int i = 0; i < 68; ++i)
        moved[size_t(i)] = QPointF(-seen[size_t(i)].y() + 50, seen[size_t(i)].x() - 20); // a quarter turn, then a shift
    const auto turned = clientForehead(moved);
    bool follows = true;
    for (int k = 0; k < 7; ++k) {
        const QPointF expected(-forehead[size_t(k)].y() + 50, forehead[size_t(k)].x() - 20);
        follows = follows && std::abs(turned[size_t(k)].x() - expected.x()) < 0.05 && std::abs(turned[size_t(k)].y() - expected.y()) < 0.05;
    }
    check(follows, "the forehead points turn and move with the landmarks");

    // The client's grey.
    QImage picture(2, 1, QImage::Format_RGB888);
    picture.setPixel(0, 0, qRgb(255, 255, 255));
    picture.setPixel(1, 0, qRgb(200, 100, 50));
    const QImage gray = clientGray(picture);
    check(gray.format() == QImage::Format_Grayscale8 && gray.constScanLine(0)[0] == 255 && gray.constScanLine(0)[1] == ((37 * 200 + 74 * 100 + 17 * 50) >> 7),
          "grey is (37 R + 74 G + 17 B) / 128");

    ClientLandmarks none;
    QString error;
    check(!readClientLandmarks("no network here", none, error) && !error.isEmpty() && !none.valid, "a file without the network is refused");
    std::array<QPointF, 68> points;
    double confidence = 0;
    check(!clientLandmarkStep(none, gray, shape, points, confidence, error), "nothing is looked for without the network");
    printf("client landmarks tests passed\n");
    return 0;
}
