// The disc an eye-colour effect draws over an iris, and the fitted face mesh's geometry.
#include "trackedfacemesh.h"

#include <cmath>
#include <cstdio>

static int failures = 0;
static void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

int main()
{
    const QSize frame(1000, 500);
    // An eye outline much larger than the iris: the disc is whole.
    const std::array<QPointF, 6> wide{QPointF(300, 250), QPointF(400, 100), QPointF(600, 100), QPointF(700, 250), QPointF(600, 400), QPointF(400, 400)};
    const GpuMesh whole = irisMesh(QPointF(500, 250), 50, 0.5f, 1.0f, wide, frame);
    const qsizetype vertices = whole.positions.size() / 2;
    check(vertices == 65 && whole.colors.size() == vertices * 4 && whole.texture0.size() == vertices * 2 && whole.indices.size() == 32 * 9,
          "the disc has a centre and two rings");
    bool inside = true, faded = true, mapped = true;
    for (qsizetype i = 1; i < vertices; ++i) {
        const double x = (whole.positions[i * 2] + 1) / 2 * frame.width() - 500, y = (1 - whole.positions[i * 2 + 1]) / 2 * frame.height() - 250;
        const double distance = std::hypot(x, y);
        const bool outer = i % 2 == 0;
        inside = inside && std::abs(distance - (outer ? 50 : 25)) < 0.01;
        faded = faded && std::abs(whole.colors[i * 4 + 3] - (outer ? 0 : 1)) < 1e-4;
        mapped = mapped && std::abs(whole.texture0[i * 2] - (x / 100 + 0.5)) < 1e-4 && std::abs(whole.texture0[i * 2 + 1] - (0.5 - y / 100)) < 1e-4;
    }
    check(inside, "the rings are at the inner and outer radius");
    check(faded, "the inner ring is opaque and the outer one clear");
    check(mapped, "the texture spans the disc's square, upright");
    check(std::abs(whole.positions[0]) < 1e-6 && std::abs(whole.positions[1]) < 1e-6 && whole.colors[3] == 1, "the centre is opaque, at its place");

    // A narrow eye: the lids cut the disc above and below, and not at the sides.
    const std::array<QPointF, 6> narrow{QPointF(300, 250), QPointF(400, 230), QPointF(600, 230), QPointF(700, 250), QPointF(600, 270), QPointF(400, 270)};
    const GpuMesh cut = irisMesh(QPointF(500, 250), 50, 0.5f, 1.0f, narrow, frame);
    double highest = 1e9, widest = 0;
    for (qsizetype i = 1; i < cut.positions.size() / 2; ++i) {
        const double x = (cut.positions[i * 2] + 1) / 2 * frame.width(), y = (1 - cut.positions[i * 2 + 1]) / 2 * frame.height();
        highest = std::min(highest, y);
        widest = std::max(widest, std::abs(x - 500));
    }
    check(std::abs(highest - 230) < 0.01 && std::abs(widest - 50) < 0.01, "the lids cut the disc and the sides are whole");
    // Straight up (step 24 of 32) the lid is 20 away, inside the opaque part: both rings stop there, opaque.
    const qsizetype up = 1 + 2 * 24;
    check(cut.colors[up * 4 + 3] == 1 && cut.colors[(up + 1) * 4 + 3] == 1 &&
              std::abs((1 - cut.positions[(up + 1) * 2 + 1]) / 2 * frame.height() - 230) < 0.01,
          "a ring stopped inside the opaque part stays opaque");
    check(irisMesh(QPointF(500, 250), 0, 0.5f, 1.0f, wide, frame).indices.isEmpty(), "no radius, no mesh");

    // The iris the tracker's helper saw: two numbers of other things, then two irises of five points.
    QList<float> extra{0.25f, 0.75f};
    for (const QPointF &centre : {QPointF(900, 250), QPointF(520, 245)})
        for (const QPointF &offset : {QPointF(0, 0), QPointF(40, 0), QPointF(0, -40), QPointF(-40, 0), QPointF(0, 40)})
            extra << float(centre.x() + offset.x()) << float(centre.y() + offset.y());
    const auto seen = trackedIris(extra, 2, wide);
    check(seen && seen->centre == QPointF(520, 245) && std::abs(seen->radius - 40) < 1e-4, "the iris inside the eye is the one taken");
    const std::array<QPointF, 6> elsewhere{QPointF(100, 50), QPointF(120, 40), QPointF(160, 40), QPointF(180, 50), QPointF(160, 60), QPointF(120, 60)};
    check(!trackedIris(extra, 2, elsewhere), "an eye with no iris seen in it has none");
    check(!trackedIris(extra.mid(0, 10), 2, wide), "a helper that read no irises gives none");

    // The fitted face mesh as geometry: parts are switched, texture vertices kept.
    FaceMeshModel model;
    model.vertexCount = 4;
    model.repeats = {0};
    model.coordinates = {QVector2D(0, 0), QVector2D(1, 0), QVector2D(1, 1), QVector2D(0, 1), QVector2D(0.5f, 0.5f)};
    model.corners = {0, 1, 2, 0, 2, 3, 4, 1, 2};
    model.partEnds = {1, 2, 2, 2, 2, 3};
    FaceMeshFit fit;
    fit.valid = true;
    fit.vertices = {QVector3D(-1, -1, -10), QVector3D(1, -1, -10), QVector3D(1, 1, -10), QVector3D(-1, 1, -10)};
    const GpuMesh3D skin = fittedFaceMesh(model, fit, true, false, false, false);
    check(skin.indices.size() == 3 && skin.vertices.size() == 5 * 15, "only the face part is drawn when the patches are off");
    check(skin.vertices[4 * 15] == -1 && skin.vertices[4 * 15 + 11] == 0.5f, "a repeated texture vertex takes its position vertex's place and its own coordinates");
    check(skin.vertices[6] > 0.99f, "normals face the camera");
    const GpuMesh3D all = fittedFaceMesh(model, fit, true, true, true, true);
    check(all.indices.size() == 9, "every part is drawn when all are on");
    check(fittedFaceMesh(model, FaceMeshFit(), true, true, true, true).indices.isEmpty(), "nothing without a fit");
    if (failures)
        return 1;
    printf("iris and fitted mesh tests passed\n");
    return 0;
}
