#include "ownmeshv3.h"

#include <QtEndian>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Our own Mesh_V3 file (trackedfacemesh.h's model, without the client's):
// reading it into the drawing's model and the fit's basis, and turning a fit
// back into the drawing's shape. No files: the smallest well-formed one.

namespace {
void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "own mesh V3 test failed: %s\n", what);
        exit(1);
    }
}

void word(QByteArray &out, quint32 value)
{
    char bytes[4];
    qToLittleEndian(value, bytes);
    out.append(bytes, 4);
}
void half(QByteArray &out, quint16 value)
{
    char bytes[2];
    qToLittleEndian(value, bytes);
    out.append(bytes, 2);
}
void real(QByteArray &out, float value)
{
    char bytes[4];
    qToLittleEndian(value, bytes);
    out.append(bytes, 4);
}

// Four points, two expressions, one identity, one face triangle, one eye piece
// triangle (three corners of their own), and eyeballs at +-1.
QByteArray madeUpMesh()
{
    QByteArray out("SCMV0001");
    word(out, 4);   // points
    word(out, 2);   // expressions
    word(out, 1);   // identities
    word(out, 7);   // texture vertices: 4 + 3 repeated
    word(out, 3);   // repeats
    word(out, 6);   // corners: two triangles
    word(out, 6);   // parts
    for (const char *name : {"JawOpen", "Puff"}) {
        out.append(char(std::strlen(name)));
        out.append(name);
    }
    const float mean[4][3] = {{-1, 0, 0}, {1, 0, 0}, {-1, 1, 0}, {1, 1, 0}};
    for (const auto &point : mean)
        for (float value : point)
            real(out, value);
    // JawOpen moves the lower two down; Puff moves all four toward the camera.
    for (int point = 0; point < 4; ++point)
        for (int axis = 0; axis < 3; ++axis)
            real(out, axis == 1 && point < 2 ? -0.5f : 0.f);
    for (int point = 0; point < 4; ++point)
        for (int axis = 0; axis < 3; ++axis)
            real(out, axis == 2 ? 0.25f : 0.f);
    // One identity shape: longer upward.
    for (int point = 0; point < 4; ++point)
        for (int axis = 0; axis < 3; ++axis)
            real(out, axis == 1 ? 0.1f : 0.f);
    word(out, 2);   // repeated texture vertex -> point 2
    word(out, 3);   // repeated texture vertex -> point 3
    word(out, 0);   // repeated texture vertex -> point 0
    half(out, 0);
    half(out, 1);
    half(out, 2);   // the face's triangle
    half(out, 4);
    half(out, 5);
    half(out, 6);   // the piece's triangle
    real(out, 0.1f);
    real(out, 0.2f);
    real(out, 0.3f);
    real(out, 0.4f);
    real(out, 0.5f);
    real(out, 0.6f);
    real(out, 0.7f);
    real(out, 0.8f);   // the face's four
    real(out, 0.9f);
    real(out, 1.0f);
    real(out, 1.1f);
    real(out, 1.2f);
    real(out, 1.3f);
    real(out, 1.4f);   // the piece's three
    word(out, 3);      // the face ends after one triangle (three corners)
    for (int i = 1; i < 6; ++i)
        word(out, 6);  // the piece is in the second part; the rest are empty
    real(out, 1.f);
    real(out, 2.f);
    real(out, 3.f);    // person's left
    real(out, -1.f);
    real(out, 2.f);
    real(out, 3.f);    // person's right
    real(out, 1.25f);  // radius
    return out;
}
} // namespace

int main()
{
    const QByteArray bytes = madeUpMesh();
    FaceMeshModel model;
    OwnFaceBasis basis;
    EyeballCentres eyes;
    QString error;
    check(readOwnFaceMesh(bytes, model, basis, eyes, error), "a well-formed own mesh reads");
    check(model.own && model.vertexCount == 4 && model.expressions == 2 && model.identities == 1,
          "the model has its sizes and is marked our own");
    check(model.expressionNames.size() == 2 && model.expressionNames[0] == "JawOpen" && model.expressionNames[1] == "Puff",
          "the expression names come through");
    check(model.corners.size() == 6 && model.corners[0] == 0 && model.corners[3] == 4, "the triangles' corners");
    check(model.repeats.size() == 3 && model.repeats[0] == 2 && model.repeats[2] == 0, "the pieces' repeated points");
    check(model.coordinates.size() == 7 && std::abs(model.coordinates[0].x() - 0.1f) < 1e-6f &&
              std::abs(model.coordinates[6].y() - 1.4f) < 1e-6f,
          "the texture coordinates");
    check(model.partEnds[FaceMeshModel::Face] == 1 && model.partEnds[FaceMeshModel::LeftEyePatch] == 2 &&
              model.partEnds[FaceMeshModel::MouthPatch] == 2,
          "the parts");
    check(basis.points == 4 && basis.expressions == 2 && basis.identities == 1 && basis.expressionNames == model.expressionNames,
          "the basis holds the same face");
    check(std::abs(basis.mean[1] - 0.0f) < 1e-6f && std::abs(basis.expression[4] + 0.5f) < 1e-6f &&
              std::abs(basis.identity[1] - 0.1f) < 1e-6f,
          "the shapes are the fit's");
    check(eyes.valid && eyes.firstIsLeft && std::abs(eyes.left.x() - 1.f) < 1e-6f && std::abs(eyes.right.x() + 1.f) < 1e-6f &&
              std::abs(eyes.radius - 1.25f) < 1e-6f && eyes.inputs == 0,
          "the eyeballs");

    // A fit comes back as the drawing takes it: the expression weights first.
    OwnFaceFit fit;
    fit.valid = true;
    fit.vertices = {QVector3D(1, 2, -3), QVector3D(4, 5, -6), QVector3D(), QVector3D()};
    fit.weights = {0.25f, 0.75f};
    fit.identity = {0.5f};
    fit.rotation = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    fit.translation = {10, 20, -30};
    const FaceMeshFit drawn = ownFaceMeshFit(model, fit);
    check(drawn.valid && drawn.vertices.size() == 4 && drawn.vertices[0] == QVector3D(1, 2, -3), "the fitted points");
    check(drawn.weights.size() == 3 && std::abs(drawn.weights[0] - 0.25f) < 1e-6f && std::abs(drawn.weights[1] - 0.75f) < 1e-6f &&
              std::abs(drawn.weights[2] - 0.5f) < 1e-6f,
          "the expressions then the identity");
    check(drawn.headToCamera.map(QVector3D()).distanceToPoint(QVector3D(10, 20, -30)) < 1e-4f,
          "the model space to the camera");

    // A file that is not ours, cut short, or with a part end out of order gives nothing.
    FaceMeshModel wrong;
    OwnFaceBasis wrongBasis;
    EyeballCentres wrongEyes;
    check(!readOwnFaceMesh(QByteArray("SCMV0002") + bytes.mid(8), wrong, wrongBasis, wrongEyes, error) && wrong.isEmpty(),
          "another version is refused");
    check(!readOwnFaceMesh(bytes.left(bytes.size() / 2), wrong, wrongBasis, wrongEyes, error) && wrong.isEmpty(),
          "a cut-short file is refused");
    // The part ends are the six numbers before the eyeballs; one that is not
    // the end of a triangle (a multiple of three) is refused.
    QByteArray brokenPart = bytes;
    const qsizetype firstPart = brokenPart.size() - 28 - 24;
    qToLittleEndian<quint32>(9, brokenPart.data() + firstPart);
    check(!readOwnFaceMesh(brokenPart, wrong, wrongBasis, wrongEyes, error), "a part end past the triangles is refused");
    return 0;
}
