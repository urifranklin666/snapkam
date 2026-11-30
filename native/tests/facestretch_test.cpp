#include "facestretch.h"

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
    const QSize frame(920, 520); // grid vertices every 20 pixels
    StretchSettings settings;
    const auto at = [&](int x, int y) { return y * settings.columns + x; };

    // One point at (400, 260) that the Lens moves 20 pixels to the right.
    QList<QPointF> shifts;
    addStretch(shifts, {QPointF(400, 260)}, {QPointF(20, 0)}, 100, frame, settings);
    check(shifts.size() == 47 * 27, "one shift per grid vertex");
    // The vertex where the point lands (420, 260) reads from where it came from.
    const QPointF landed = shifts[at(21, 13)];
    check(landed.x() < -18 && landed.x() > -20.001 && std::abs(landed.y()) < 1e-9, "the picture is read from where the point came from");
    check(std::abs(shifts[at(19, 13)].x()) < std::abs(landed.x()), "the pull is strongest where the point lands");
    check(std::abs(shifts[at(0, 0)].x()) < 1e-6 && std::abs(shifts[at(46, 26)].x()) < 1e-6, "far from the face nothing moves");
    // The pull falls off with distance.
    check(std::abs(shifts[at(24, 13)].x()) < std::abs(shifts[at(22, 13)].x()), "and falls off with distance");

    // A second face adds to the first.
    const QPointF before = shifts[at(21, 13)];
    addStretch(shifts, {QPointF(420, 260)}, {QPointF(0, 10)}, 100, frame, settings);
    check(shifts[at(21, 13)].y() < -5 && std::abs(shifts[at(21, 13)].x() - before.x()) < 1e-9, "faces add up");

    // Nothing to do leaves a grid of zeros.
    QList<QPointF> none;
    addStretch(none, {}, {}, 100, frame, settings);
    check(none.size() == 47 * 27 && none[at(10, 10)].isNull(), "no points, no pull");
    addStretch(none, {QPointF(1, 1)}, {}, 100, frame, settings);
    check(none[at(0, 0)].isNull(), "mismatched lists are ignored");

    // The vertex layout the warp draws: clip position, then the read offset with y up.
    const QList<float> vertices = stretchVertices(shifts, frame, settings);
    check(vertices.size() == 47 * 27 * 4, "four numbers per vertex");
    check(vertices[0] == -1 && vertices[1] == 1 && vertices[at(46, 26) * 4] == 1 && vertices[at(46, 26) * 4 + 1] == -1,
          "the grid spans the frame, top row first");
    const float *v = vertices.constData() + at(21, 13) * 4;
    check(std::abs(v[2] - float(2 * shifts[at(21, 13)].x() / 920)) < 1e-6 && v[3] > 0, "offsets are in clip units with y up");
    check(stretchVertices({}, frame, settings).isEmpty(), "a grid of the wrong size gives nothing");

    if (failures == 0)
        printf("face stretch tests passed\n");
    return failures ? 1 : 0;
}
