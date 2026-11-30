#include "facetrack.h"

#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}
static bool near(QPointF a, QPointF b, double tolerance = 1e-6)
{
    return std::hypot(a.x() - b.x(), a.y() - b.y()) < tolerance;
}

// Eyes 60 apart about (300, 200), turned by `roll`.
static Landmarks face(double roll)
{
    Landmarks points;
    for (int i = 0; i < 68; ++i) {
        QPointF local(0, 40); // everything else below the eyes
        if (i >= 36 && i < 42)
            local = {-30, 0};
        if (i >= 42 && i < 48)
            local = {30, 0};
        points[i] = QPointF(300, 200) + rotated(local, roll);
    }
    return points;
}

int main()
{
    const FacePose level = facePose(face(0));
    check(near(level.center, {300, 200}) && std::abs(level.roll) < 1e-9 && std::abs(level.size - 60) < 1e-9,
          "pose of a level face");
    const FacePose tilted = facePose(face(0.7));
    check(std::abs(tilted.roll - 0.7) < 1e-9 && std::abs(tilted.size - 60) < 1e-9, "pose of a tilted face");

    // A box found on the level face, 20 below the eyes and 150 wide.
    const BoxFit fit = fitBox(level, {300, 220}, 150);
    check(near(fit.offset, {0, 20.0 / 60}) && std::abs(fit.ratio - 2.5) < 1e-9, "box in eye distances");
    const CropMap same = cropMap(level, fit, 256, 128);
    check(near(same.toImage({128, 128}), {300, 220}), "the crop center is the box center");
    check(near(same.toImage({192, 128}), {375, 220}), "the box's right edge maps to its edge in the frame");

    // The same face tilted: the box turns with it, and crop "down" is the face's down.
    const CropMap turned = cropMap(tilted, fit, 256, 128);
    check(near(turned.boxCenter, QPointF(300, 200) + rotated({0, 20}, 0.7)), "the box follows the tilt");
    check(near(turned.toImage({128, 192}) - turned.boxCenter, rotated({0, 75}, 0.7)), "the crop is upright for the face");

    // Twice as near: the box doubles.
    Landmarks big = face(0);
    for (auto &point : big)
        point = QPointF(300, 200) + (point - QPointF(300, 200)) * 2;
    check(std::abs(cropMap(facePose(big), fit, 256, 128).scale - 2 * same.scale) < 1e-9, "the box grows with the face");

    // A head turned to the side: eyes closer together, nose as long as before.
    Landmarks front = face(0);
    front[33] = {300, 245};
    const double ratio = noseRatio(front);
    check(std::abs(ratio - 60.0 / 45) < 1e-9, "eye distance over nose length");
    Landmarks turnedHead = front;
    for (auto &point : turnedHead)
        point.setX(300 + (point.x() - 300) * 0.6);
    check(std::abs(facePose(turnedHead).size - 36) < 1e-9, "the eyes alone make a turned head look smaller");
    check(std::abs(facePose(turnedHead, ratio).size - 60) < 1e-9, "with the nose it keeps its size");
    check(std::abs(facePose(front, ratio).size - 60) < 1e-9, "a frontal face is unchanged");

    // A shape moved, doubled and turned is found again.
    Landmarks spread;
    for (int i = 0; i < 68; ++i)
        spread[i] = {100 + 7.0 * (i % 9), 80 + 5.0 * (i / 9)};
    for (int i = 36; i < 42; ++i)
        spread[i] = {110, 90};
    for (int i = 42; i < 48; ++i)
        spread[i] = {150, 90};
    Landmarks placed;
    for (int i = 0; i < 68; ++i)
        placed[i] = QPointF(40, -20) + rotated(spread[i], 0.4) * 2;
    const Placement where = fitPlacement(spread, placed);
    check(std::abs(where.scale - 2) < 1e-9 && std::abs(where.angle - 0.4) < 1e-9 && near(where.center, centroid(placed)),
          "placement of a moved shape");

    FaceSmoother smoother;
    smoother.start(spread);
    check(near(smoother.points()[10], spread[10]), "the first points come back unchanged");
    // Noise that differs from point to point is mostly held.
    Landmarks noisy = spread;
    for (int i = 0; i < 68; ++i)
        noisy[i] += QPointF((i % 3 - 1) * 0.4, ((i + 1) % 3 - 1) * 0.4);
    check(smoother.update(noisy), "noisy points are accepted");
    double moved = 0;
    for (int i = 0; i < 68; ++i)
        moved = std::max(moved, std::hypot(smoother.points()[i].x() - spread[i].x(), smoother.points()[i].y() - spread[i].y()));
    check(moved < 0.2, "point noise is held back");
    // The whole face moving is followed at once.
    smoother.start(spread);
    Landmarks shifted = spread;
    for (auto &point : shifted)
        point += QPointF(12, 0);
    check(smoother.update(shifted) && near(smoother.points()[10], shifted[10], 1e-6), "a real move is followed at once");
    // Points that cannot be this face are refused.
    smoother.start(spread);
    Landmarks huge = spread;
    for (auto &point : huge)
        point = centroid(spread) + (point - centroid(spread)) * 1.6;
    check(!smoother.update(huge) && near(smoother.points()[10], spread[10]), "a jump in size is refused");
    Landmarks scrambled = spread;
    for (int i = 0; i < 68; ++i)
        scrambled[i] = spread[(i * 37 + 11) % 68];
    check(!smoother.update(scrambled), "another shape is refused");
    check(smoother.update(huge, true) && near(smoother.points()[10], huge[10], 1e-6), "a correction is taken as it is");

    // The mesh model's square.
    const MeshRect first = meshRectFromBox({300, 200}, 100);
    check(near(first.center, {300, 190}) && first.side == 150 && first.angle == 0, "first square from a detector box");
    check(near(first.toImage({96, 96}, 192), {300, 190}) && near(first.toImage({192, 96}, 192), {375, 190}),
          "crop points map into the square");
    MeshPoints mesh;
    for (int i = 0; i < 468; ++i)
        mesh[i] = QPointF(100 + (i % 26) * 4, 50 + (i / 26) * 5); // 100 wide, 85 high
    mesh[33] = {120, 80};
    mesh[263] = {180, 80};
    const MeshRect level2 = meshRect(mesh);
    check(near(level2.center, {150, 92.5}) && std::abs(level2.side - 150) < 1e-9 && std::abs(level2.angle) < 1e-9,
          "next square from the points");
    MeshPoints leaning;
    for (int i = 0; i < 468; ++i)
        leaning[i] = QPointF(40, 30) + rotated(mesh[i], 0.5);
    const MeshRect turned2 = meshRect(leaning);
    check(std::abs(turned2.angle - 0.5) < 1e-9 && std::abs(turned2.side - 150) < 1e-9 &&
              near(turned2.center, QPointF(40, 30) + rotated({150, 92.5}, 0.5)),
          "the square turns with the face");
    {
        // Every row of the mesh map names three mesh points with weights summing to 1,
        // so a mesh moved as a whole moves the face points with it.
        bool valid = true;
        for (const MeshMapRow &row : meshMap()) {
            valid = valid && std::abs(row.weight[0] + row.weight[1] + row.weight[2] - 1) < 1e-3;
            for (int index : row.index)
                valid = valid && index >= 0 && index < 468;
        }
        check(valid, "the mesh map is well formed");
        const auto before = facePointsFromMesh(mesh), after = facePointsFromMesh(leaning);
        bool follows = true;
        for (size_t i = 0; i < before.size(); ++i)
            follows = follows && near(after[i], QPointF(40, 30) + rotated(before[i], 0.5), 1e-2);
        check(follows, "face points follow a moved and turned mesh");
    }

    if (failures == 0)
        printf("face track tests passed\n");
    return failures ? 1 : 0;
}
