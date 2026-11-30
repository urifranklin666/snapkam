#include "candide.h"
#include "candidefit.h"

#include <QFile>
#include <cmath>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}

// A model with a vertex for every landmark pair, scattered in a face-like slab,
// one shape unit (wider) and one animation unit (jaw down).
static CandideModel testModel()
{
    CandideModel model;
    for (int i = 0; i < 115; ++i) {
        const double a = i * 2.399963; // golden angle: an even scatter
        const double r = 0.15 + 0.85 * std::sqrt((i + 0.5) / 115);
        model.vertices.append(QVector3D(0.55 * r * std::cos(a), r * std::sin(a), 0.4 * std::cos(a * 1.7) - 0.2 * r));
    }
    model.faces.append({0, 1, 2});
    CandideUnit wide, jaw;
    wide.name = "wide";
    // Only the upper half widens. Widening everything would be the same as a
    // larger and less turned head, which no fit could tell apart.
    for (int i = 0; i < 115; ++i)
        if (model.vertices[i].y() > 0.2)
            wide.moves.append({i, QVector3D(0.2 * model.vertices[i].x(), 0, 0)});
    jaw.name = "jaw";
    jaw.low = 0;
    jaw.high = 1.5;
    for (int i = 0; i < 115; ++i)
        if (model.vertices[i].y() < -0.3)
            jaw.moves.append({i, QVector3D(0, -0.15, 0.02)});
    model.shape.append(wide);
    model.animation.append(jaw);
    return model;
}

// Landmarks of the model with a known pose.
static QList<QPointF> landmarksFor(const CandideModel &model, double yaw, double pitch, double roll, double scale, QPointF at,
                                   double wide, double jaw)
{
    const double y = yaw * M_PI / 180, p = pitch * M_PI / 180, r = roll * M_PI / 180;
    // R = Rz(-roll) * Rx(-pitch) * Ry(yaw), matching the angle meanings in candidefit.h.
    const double ry[3][3] = {{std::cos(y), 0, std::sin(y)}, {0, 1, 0}, {-std::sin(y), 0, std::cos(y)}};
    const double rx[3][3] = {{1, 0, 0}, {0, std::cos(p), std::sin(p)}, {0, -std::sin(p), std::cos(p)}};
    const double rz[3][3] = {{std::cos(r), std::sin(r), 0}, {-std::sin(r), std::cos(r), 0}, {0, 0, 1}};
    double m[3][3] = {}, full[3][3] = {};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k)
                m[i][j] += rx[i][k] * ry[k][j];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k)
                full[i][j] += rz[i][k] * m[k][j];
    const auto shaped = model.shaped({wide}, {jaw});
    QList<QPointF> landmarks(75);
    for (const auto &pair : candideLandmarks()) {
        const QVector3D v = shaped[pair.vertex];
        landmarks[pair.landmark] = QPointF(at.x() + scale * (full[0][0] * v.x() + full[0][1] * v.y() + full[0][2] * v.z()),
                                           at.y() - scale * (full[1][0] * v.x() + full[1][1] * v.y() + full[1][2] * v.z()));
    }
    return landmarks;
}

int main(int argc, char **argv)
{
    // Decoding and parsing.
    const QByteArray text = "# Candide-test\n# VERTEX LIST:\n4\n0 1 0\n1 0 0\n-1 0 0\n0 -1 0.5\n# FACE LIST:\n2\n0 1 2\n1 2 3\n"
                            "# ANIMATION UNITS LIST:\n1\n\n# 0 AUV11 JawDrop\n1\n3 0 -0.2 0.1\n0.0 1.5\n"
                            "# SHAPE UNITS LIST:\n1\n\n# Face width\n2\n1 0.1 0 0\n2 -0.1 0 0\n"
                            "# DEFORMATION UNITS LIST:\n0\n\n#BOUND VERTICIES LIST\n2\n0 3\n\n#FACE PLANES LIST\n3\n1 0\n1\n";
    check(decodeCandide(decodeCandide(text)) == text && decodeCandide(text) != text, "decoding is its own inverse");
    CandideModel small;
    QString error;
    check(parseCandide(text, small, error), "a model is parsed");
    check(small.vertices.size() == 4 && small.faces.size() == 2 && small.animation.size() == 1 && small.shape.size() == 1,
          "with its vertices, faces and units");
    check(small.animation.value(0).name == "0 AUV11 JawDrop" && small.animation.value(0).high == 1.5 &&
              small.shape.value(0).name == "Face width",
          "units keep their names and ranges");
    check(small.bound == QList<int>({0, 3}) && small.planes.size() == 2, "and the client's extra lists");
    check(!small.isEmpty() && small.shaped({1.0}, {0.5})[1] == QVector3D(1.1f, 0, 0) &&
              std::abs(small.shaped({1.0}, {0.5})[3].y() + 1.1f) < 1e-6,
          "unit weights move vertices");
    CandideModel broken;
    check(!parseCandide(QByteArray(text).replace("3 0 -0.2 0.1", "9 0 -0.2 0.1"), broken, error) && broken.isEmpty(),
          "a unit moving a missing vertex is refused");
    check(!parseCandide(text.left(text.indexOf("# SHAPE")), broken, error), "a truncated model is refused");

    // Fitting: a known pose and known weights are recovered.
    const CandideModel model = testModel();
    const CandideFit level = fitCandide(model, landmarksFor(model, 0, 0, 0, 120, {640, 360}, 0, 0));
    check(level.valid && std::abs(level.yaw) < 0.2 && std::abs(level.pitch) < 0.2 && std::abs(level.roll) < 0.2 &&
              std::abs(level.scale - 120) < 0.5,
          "a face looking at the camera");
    check(std::hypot(level.translation.x() - 640, level.translation.y() - 360) < 0.5 && level.residual < 0.005,
          "is placed where it is");
    const CandideFit turned = fitCandide(model, landmarksFor(model, 35, -12, 20, 90, {500, 300}, 0.6, 0.8));
    if (argc == 3)
        fprintf(stderr, "turned: yaw %.2f pitch %.2f roll %.2f scale %.2f shape %.3f jaw %.3f residual %.4f\n", turned.yaw, turned.pitch,
                turned.roll, turned.scale, turned.shape.value(0), turned.animation.value(0), turned.residual);
    check(turned.valid && std::abs(turned.yaw - 35) < 1 && std::abs(turned.pitch + 12) < 1 && std::abs(turned.roll - 20) < 1,
          "a turned, tipped and tilted face gives its angles");
    check(std::abs(turned.scale - 90) < 1.5 && std::abs(turned.shape.value(0) - 0.6) < 0.1 &&
              std::abs(turned.animation.value(0) - 0.8) < 0.1,
          "and its size, proportions and expression");
    check(turned.vertices.size() == model.vertices.size(), "every vertex is placed in the picture");
    // Weights stay inside their ranges.
    const CandideFit wide = fitCandide(model, landmarksFor(model, 0, 0, 0, 100, {0, 0}, 0, 4));
    check(wide.animation.value(0) <= 1.5 + 1e-9, "weights stay inside their ranges");
    // The previous fit holds the proportions steady against one frame's noise.
    QList<QPointF> noisy = landmarksFor(model, 5, 0, 0, 100, {0, 0}, 0.6, 0);
    for (int i = 0; i < noisy.size(); ++i)
        noisy[i] += QPointF(((i * 7) % 5 - 2) * 0.8, ((i * 3) % 5 - 2) * 0.8);
    const CandideFit calm = fitCandide(model, landmarksFor(model, 5, 0, 0, 100, {0, 0}, 0.6, 0));
    const CandideFit free = fitCandide(model, noisy), kept = fitCandide(model, noisy, &calm);
    check(std::abs(kept.shape.value(0) - 0.6) <= std::abs(free.shape.value(0) - 0.6) + 1e-9,
          "the previous fit steadies the proportions");
    check(!fitCandide(model, QList<QPointF>(10)).valid, "too few landmarks give no fit");

    // The client's own model, when the bundle is given.
    if (argc == 2) {
        CandideModel real;
        error.clear();
        check(loadCandide(argv[1], real, error), "the client's model loads");
        check(real.vertices.size() == 115 && real.faces.size() == 186 && real.animation.size() == 14 && real.shape.size() == 11,
              "115 vertices, 186 faces, 14 animation units, 11 shape units");
        bool mapped = true;
        for (const auto &pair : candideLandmarks())
            mapped = mapped && pair.vertex < real.vertices.size() && pair.landmark < 68;
        check(mapped, "every landmark pair names a vertex of it");
        if (!error.isEmpty())
            fprintf(stderr, "%s\n", qPrintable(error));
    }
    if (failures == 0)
        printf("candide tests passed\n");
    return failures ? 1 : 0;
}
