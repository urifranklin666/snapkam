#include "ownfacefit.h"

#include <QtEndian>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "own face fit test failed: %s\n", what);
        exit(1);
    }
}

void number(QByteArray &out, quint32 value)
{
    char bytes[4];
    qToLittleEndian(value, bytes);
    out.append(bytes, 4);
}

void real(QByteArray &out, float value)
{
    char bytes[4];
    qToLittleEndian(value, bytes);
    out.append(bytes, 4);
}

// A made-up face: points on a bumpy sheet 14 across, one shape that opens a "mouth" (the lower
// points move down) and one that puffs the cheeks; a person's own shape is a longer upper face.
QByteArray madeUpBasis(int side)
{
    const int points = side * side;
    QByteArray out("SKFB");
    number(out, 1);
    number(out, quint32(points));
    number(out, 2);
    number(out, 1);
    for (const char *name : {"JawOpen", "Puff"}) {
        out.append(char(strlen(name)));
        out.append(name);
    }
    std::vector<float> mean;
    for (int row = 0; row < side; ++row)
        for (int column = 0; column < side; ++column) {
            const float x = -7 + 14.f * column / (side - 1), y = -8 + 16.f * row / (side - 1);
            mean.insert(mean.end(), {x, y, 6 - 0.08f * x * x - 0.05f * y * y + 0.3f * std::sin(x + 2 * y)});
        }
    for (float value : mean)
        real(out, value);
    for (int i = 0; i < points; ++i) { // JawOpen
        const float y = mean[size_t(i) * 3 + 1];
        real(out, 0);
        real(out, y < -2 ? -3 * (-2 - y) / 6 : 0);
        real(out, 0);
    }
    for (int i = 0; i < points; ++i) { // Puff
        real(out, 0);
        real(out, 0);
        real(out, std::exp(-std::pow(mean[size_t(i) * 3 + 1] + 3, 2) / 4) * std::abs(mean[size_t(i) * 3]) / 7);
    }
    for (int i = 0; i < points; ++i) { // identity: a longer upper face
        const float y = mean[size_t(i) * 3 + 1];
        real(out, 0);
        real(out, y > 1 ? 0.12f * (y - 1) : 0);
        real(out, 0);
    }
    return out;
}
} // namespace

int main()
{
    QString error;
    OwnFaceBasis basis;
    const QByteArray file = madeUpBasis(9);
    check(readOwnFaceBasis(file, basis, error), "a well-formed file is read");
    check(basis.points == 81 && basis.expressions == 2 && basis.identities == 1, "its sizes are kept");
    check(basis.expressionIndex("Puff") == 1 && basis.expressionIndex("Other") == -1, "its names are found");
    OwnFaceBasis refused;
    check(!readOwnFaceBasis(file.left(file.size() - 4), refused, error) && refused.isEmpty(), "a file cut short is refused");
    check(!readOwnFaceBasis(QByteArray("SKFX") + file.mid(4), refused, error), "another header is refused");

    // A face with the mouth open, turned and off to one side, seen through a pinhole.
    const QSize frame(1280, 720);
    const double focal = 736.2;
    const double jaw = 0.6, wide = 1.0;
    const double yaw = 0.3, pitch = -0.15, roll = 0.2;
    const double cy = std::cos(yaw), sy = std::sin(yaw), cx = std::cos(pitch), sx = std::sin(pitch), cz = std::cos(roll), sz = std::sin(roll);
    // Rz Ry Rx
    const double r[9] = {cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx, sz * cy, sz * sy * sx + cz * cx,
                         sz * sy * cx - cz * sx, -sy, cy * sx, cy * cx};
    const double t[3] = {6, -4, -55};
    QList<QPointF> points;
    for (int i = 0; i < basis.points; ++i) {
        double p[3];
        for (int k = 0; k < 3; ++k)
            p[k] = basis.mean[size_t(i) * 3 + size_t(k)] + jaw * basis.expression[size_t(i) * 3 + size_t(k)] +
                   wide * basis.identity[size_t(i) * 3 + size_t(k)];
        const double x = r[0] * p[0] + r[1] * p[1] + r[2] * p[2] + t[0], y = r[3] * p[0] + r[4] * p[1] + r[5] * p[2] + t[1],
                     z = r[6] * p[0] + r[7] * p[1] + r[8] * p[2] + t[2];
        points.append({(frame.width() - 1) / 2.0 + focal * x / -z, (frame.height() - 1) / 2.0 - focal * y / -z});
    }
    const OwnFaceFit fit = fitOwnFace(basis, points, frame, focal, {}, nullptr);
    check(fit.valid, "the face is fitted");
    if (getenv("SHOW"))
        fprintf(stderr, "residual %.3f jaw %.3f puff %.3f identity %.3f t %.2f %.2f %.2f\n", fit.residual, fit.weights[0], fit.weights[1], fit.identity[0], fit.translation[0], fit.translation[1], fit.translation[2]);
    check(fit.residual < 0.5, "the fitted face lies on the points");
    check(std::abs(fit.weights[0] - jaw) < 0.08, "the open mouth is read");
    check(fit.weights[1] < 0.1, "a shape that is not there stays out");
    double turned = 0;
    for (int k = 0; k < 9; ++k)
        turned = std::max(turned, std::abs(fit.rotation[size_t(k)] - r[k]));
    check(turned < 0.03, "the turn comes back");
    check(std::abs(fit.translation[0] - t[0]) < 0.5 && std::abs(fit.translation[1] - t[1]) < 0.5, "the place across the picture comes back");
    check(std::abs(fit.translation[2] - t[2]) < 2.0, "the distance comes back");
    // The points handed back are the tracked ones at the fitted depth.
    check(int(fit.vertices.size()) == basis.points && int(fit.model.size()) == basis.points, "every point is handed back");
    const QVector3D first = fit.vertices[0];
    check(std::abs((frame.width() - 1) / 2.0 + focal * first.x() / -first.z() - points[0].x()) < 0.01, "a point is seen where the tracker saw it");
    const QVector3D again = fit.toCamera(fit.model[0]);
    check((again - first).length() < 1e-3f, "the basis's space and the camera's agree");

    // Carried from frame to frame: the same face again settles and stays put.
    OwnFaceState state;
    OwnFaceFit carried;
    for (int i = 0; i < 5; ++i)
        carried = fitOwnFace(basis, points, frame, focal, {float(jaw), 0.f}, &state);
    check(carried.valid && state.frames == 5 && state.placed, "a carried face counts its frames");
    check(carried.residual < 0.5 && std::abs(carried.weights[0] - jaw) < 0.08, "and fits as well");

    // Nothing to fit.
    check(!fitOwnFace(basis, points.mid(0, 10), frame, focal, {}, nullptr).valid, "too few points give no fit");
    check(!fitOwnFace(OwnFaceBasis(), points, frame, focal, {}, nullptr).valid, "no basis gives no fit");
    printf("own face fit test passed\n");
    return 0;
}
