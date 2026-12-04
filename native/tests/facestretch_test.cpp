#include "facestretch.h"

#include <QLineF>

#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}

int main()
{
    const QSize frame(1280, 720);
    // The read offset of the grid vertex nearest a place in the frame, in frame pixels (x right, y down).
    const auto offsetAt = [&](const StretchGrid &grid, double x, double y) {
        const int cx = int(std::lround(x / frame.width() * (grid.columns - 1)));
        const int cy = int(std::lround(y / frame.height() * (grid.rows - 1)));
        const float *v = grid.vertices.constData() + (cy * grid.columns + cx) * 4;
        return QPointF(v[2] * frame.width() / 2.0, -v[3] * frame.height() / 2.0);
    };

    // The grid: the frame fitted inside 720 by 1280, cells of 16, an even number each way.
    const StretchGrid still = stretchGrid({}, 100, frame);
    check(still.columns == 47 && still.rows == 27, "a wide frame gets 46 by 26 cells");
    check(still.vertices.size() == 47 * 27 * 4, "four numbers per vertex");
    check(still.vertices[0] == -1 && still.vertices[1] == 1, "the first vertex is the top left corner");
    check(still.vertices[(47 * 27 - 1) * 4] == 1 && still.vertices[(47 * 27 - 1) * 4 + 1] == -1, "the last is the bottom right");
    check(offsetAt(still, 640, 360).isNull(), "nothing held, nothing moves");
    const StretchGrid tall = stretchGrid({}, 100, QSize(720, 1280));
    check(tall.columns == 47 && tall.rows == 81, "a tall frame gets 46 by 80 cells");
    check(stretchGrid({}, 100, QSize()).vertices.isEmpty(), "no frame, no grid");

    // Points held where they are leave the picture alone.
    const StretchGrid pinned = stretchGrid({{QPointF(600, 300), QPointF(600, 300), 3}, {QPointF(700, 400), QPointF(700, 400), 3}}, 100, frame);
    check(QLineF(QPointF(), offsetAt(pinned, 640, 360)).length() < 1e-6, "points that do not move pull nothing");

    // A patch of points all moved 40 pixels to the right carries the picture with it:
    // where they land, the picture is read from 40 pixels to the left.
    QList<StretchHold> patch;
    for (int y = 280; y <= 440; y += 40)
        for (int x = 520; x <= 680; x += 40)
            patch.append({QPointF(x, y), QPointF(x + 40, y), 3});
    const StretchGrid moved = stretchGrid(patch, 10, frame);
    const QPointF middle = offsetAt(moved, 640, 360);
    check(middle.x() < -34 && middle.x() > -41 && std::abs(middle.y()) < 2, "the picture is read from where the points came from");
    check(std::abs(offsetAt(moved, 640, 60).x()) < std::abs(middle.x()) / 2, "the pull falls off away from the points");
    check(std::abs(offsetAt(moved, 30, 360).x()) < 3 && std::abs(offsetAt(moved, 1250, 360).x()) < 3, "the frame's edges hold still");

    // Rigid: points turned a quarter turn about (640, 360) turn the picture between them.
    QList<StretchHold> turned;
    for (int k = 0; k < 8; ++k) {
        const double angle = k * M_PI / 4;
        const QPointF from(640 + 80 * std::cos(angle), 360 + 80 * std::sin(angle));
        const QPointF to(640 - 80 * std::sin(angle), 360 + 80 * std::cos(angle));
        turned.append({from, to, 3});
    }
    const StretchGrid spun = stretchGrid(turned, 10, frame);
    check(QLineF(QPointF(), offsetAt(spun, 640, 360)).length() < 6, "the centre of a turn stays");
    // The cell 40 to the right of the centre holds what was 40 above it... read back a quarter turn.
    const QPointF right = offsetAt(spun, 683, 360);
    check(right.x() < -25 && right.y() < -25, "a turn of the points turns the picture");

    // A point with no hold is not used at all, however far it moves.
    QList<StretchHold> loose = patch;
    loose.append({QPointF(640, 600), QPointF(640, 200), 0});
    const StretchGrid same = stretchGrid(loose, 10, frame);
    check(same.vertices == moved.vertices, "a point with no hold is left out");

    // A larger face smooths more widely.
    const StretchGrid soft = stretchGrid(patch, 400, frame);
    check(std::abs(offsetAt(soft, 640, 360).x()) < std::abs(middle.x()), "the smoothing grows with the face");

    if (failures == 0)
        printf("face stretch tests passed\n");
    return failures ? 1 : 0;
}
