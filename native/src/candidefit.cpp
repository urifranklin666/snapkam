#include "candidefit.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
struct V3 {
    double x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 normalized(V3 a)
{
    const double length = std::sqrt(dot(a, a));
    return length > 0 ? a * (1 / length) : a;
}
V3 from(const QVector3D &v) { return {v.x(), v.y(), v.z()}; }

// Solves a x = b in place (a is n x n, row-major). False when singular.
bool solve(std::vector<double> &a, std::vector<double> &b, int n)
{
    for (int column = 0; column < n; ++column) {
        int pivot = column;
        for (int row = column + 1; row < n; ++row)
            if (std::abs(a[row * n + column]) > std::abs(a[pivot * n + column]))
                pivot = row;
        if (std::abs(a[pivot * n + column]) < 1e-12)
            return false;
        if (pivot != column) {
            for (int k = 0; k < n; ++k)
                std::swap(a[column * n + k], a[pivot * n + k]);
            std::swap(b[column], b[pivot]);
        }
        for (int row = column + 1; row < n; ++row) {
            const double factor = a[row * n + column] / a[column * n + column];
            for (int k = column; k < n; ++k)
                a[row * n + k] -= factor * a[column * n + k];
            b[row] -= factor * b[column];
        }
    }
    for (int row = n - 1; row >= 0; --row) {
        for (int k = row + 1; k < n; ++k)
            b[row] -= a[row * n + k] * b[k];
        b[row] /= a[row * n + row];
    }
    return true;
}

const double shapeLimit = 1.5;   // shape unit weights are kept within this
const double unitPull = 0.02;    // keeps weights small where the landmarks say little (share of each unit's own strength)
const double shapeHold = 3.0;    // holds shape units to the previous frame's (same measure)
const int rounds = 12;
} // namespace

QPointF CandideFit::project(const QVector3D &point) const
{
    const double x = rotation[0][0] * point.x() + rotation[0][1] * point.y() + rotation[0][2] * point.z();
    const double y = rotation[1][0] * point.x() + rotation[1][1] * point.y() + rotation[1][2] * point.z();
    return {translation.x() + scale * x, translation.y() - scale * y}; // the picture's y points down
}

CandideFit fitCandide(const CandideModel &model, const QList<QPointF> &landmarks, const CandideFit *previous)
{
    CandideFit fit;
    const auto &pairs = candideLandmarks();
    const int count = int(pairs.size());
    for (const auto &pair : pairs)
        if (pair.vertex >= model.vertices.size() || pair.landmark >= landmarks.size())
            return fit;
    const int shapes = int(model.shape.size()), animations = int(model.animation.size()), units = shapes + animations;
    fit.shape = QList<double>(shapes, 0.0);
    fit.animation = QList<double>(animations, 0.0);
    const bool held = previous && previous->valid && previous->shape.size() == shapes && previous->animation.size() == animations;
    if (held) {
        fit.shape = previous->shape;
        fit.animation = previous->animation;
    }
    // Each unit's movement of each landmark vertex.
    std::vector<V3> moves(size_t(units) * count);
    const auto fill = [&](const QList<CandideUnit> &list, int first) {
        for (int u = 0; u < list.size(); ++u)
            for (const auto &move : list[u].moves)
                for (int i = 0; i < count; ++i)
                    if (pairs[i].vertex == move.vertex)
                        moves[size_t(first + u) * count + i] = from(move.offset);
    };
    fill(model.shape, 0);
    fill(model.animation, shapes);

    std::vector<V3> points(count);
    std::vector<double> qx(count), qy(count);
    double meanX = 0, meanY = 0;
    for (int i = 0; i < count; ++i) {
        qx[i] = landmarks[pairs[i].landmark].x();
        qy[i] = -landmarks[pairs[i].landmark].y(); // y up, like the model
        meanX += qx[i] / count;
        meanY += qy[i] / count;
    }
    V3 r1{1, 0, 0}, r2{0, 1, 0};
    double scale = 0, tx = 0, ty = 0;
    for (int round = 0; round < rounds; ++round) {
        const QList<QVector3D> current = model.shaped(fit.shape, fit.animation);
        V3 middle;
        for (int i = 0; i < count; ++i) {
            points[i] = from(current[pairs[i].vertex]);
            middle = middle + points[i] * (1.0 / count);
        }
        // Pose: the best affine map of the centered points, made into a rotation and a scale.
        std::vector<double> normal(9, 0.0), right1(3, 0.0), right2(3, 0.0);
        for (int i = 0; i < count; ++i) {
            const V3 p = points[i] - middle;
            const double c[3] = {p.x, p.y, p.z};
            for (int a = 0; a < 3; ++a) {
                for (int b = 0; b < 3; ++b)
                    normal[a * 3 + b] += c[a] * c[b];
                right1[a] += c[a] * (qx[i] - meanX);
                right2[a] += c[a] * (qy[i] - meanY);
            }
        }
        std::vector<double> copy = normal;
        if (!solve(copy, right1, 3) || !solve(normal, right2, 3))
            return fit;
        const V3 m1{right1[0], right1[1], right1[2]}, m2{right2[0], right2[1], right2[2]};
        scale = (std::sqrt(dot(m1, m1)) + std::sqrt(dot(m2, m2))) / 2;
        if (scale <= 0)
            return fit;
        const V3 a = normalized(m1), b = normalized(m2);
        const double lean = dot(a, b);
        r1 = normalized(a - b * (lean / 2));
        r2 = normalized(b - a * (lean / 2));
        tx = meanX - scale * dot(r1, middle);
        ty = meanY - scale * dot(r2, middle);
        if (units == 0 || round == rounds - 1)
            break;
        // Weights: least squares on what the pose leaves over, in model units.
        std::vector<double> lhs(size_t(units) * units, 0.0), rhs(units, 0.0);
        for (int i = 0; i < count; ++i) {
            // What the base vertex (no units) leaves over.
            const V3 base = from(model.vertices[pairs[i].vertex]);
            const double ex = (qx[i] - tx) / scale - dot(r1, base), ey = (qy[i] - ty) / scale - dot(r2, base);
            for (int u = 0; u < units; ++u) {
                const V3 mu = moves[size_t(u) * count + i];
                const double ux = dot(r1, mu), uy = dot(r2, mu);
                if (ux == 0 && uy == 0)
                    continue;
                rhs[u] += ux * ex + uy * ey;
                for (int v = 0; v < units; ++v) {
                    const V3 mv = moves[size_t(v) * count + i];
                    lhs[size_t(u) * units + v] += ux * dot(r1, mv) + uy * dot(r2, mv);
                }
            }
        }
        for (int u = 0; u < units; ++u) {
            const double own = lhs[size_t(u) * units + u];
            lhs[size_t(u) * units + u] += unitPull * own + 1e-9;
            if (held && u < shapes) {
                lhs[size_t(u) * units + u] += shapeHold * own;
                rhs[u] += shapeHold * own * previous->shape[u];
            }
        }
        if (!solve(lhs, rhs, units))
            break;
        for (int u = 0; u < shapes; ++u)
            fit.shape[u] = std::clamp(rhs[u], -shapeLimit, shapeLimit);
        for (int u = 0; u < animations; ++u)
            fit.animation[u] = std::clamp(rhs[shapes + u], model.animation[u].low, model.animation[u].high);
    }
    const V3 r3 = cross(r1, r2);
    const V3 rows[3] = {r1, r2, r3};
    for (int i = 0; i < 3; ++i) {
        fit.rotation[i][0] = rows[i].x;
        fit.rotation[i][1] = rows[i].y;
        fit.rotation[i][2] = rows[i].z;
    }
    fit.scale = scale;
    fit.translation = QPointF(tx, -ty);
    const double degrees = 180 / M_PI;
    // The rotation is roll about the view axis, after pitch, after yaw.
    fit.yaw = std::atan2(-fit.rotation[2][0], fit.rotation[2][2]) * degrees;
    fit.pitch = std::asin(std::clamp(-fit.rotation[2][1], -1.0, 1.0)) * degrees;
    fit.roll = std::atan2(fit.rotation[0][1], fit.rotation[1][1]) * degrees;
    const QList<QVector3D> final = model.shaped(fit.shape, fit.animation);
    double error = 0;
    fit.valid = true;
    for (const QVector3D &vertex : final)
        fit.vertices.append(fit.project(vertex));
    for (int i = 0; i < count; ++i) {
        const QPointF off = fit.vertices[pairs[i].vertex] - landmarks[pairs[i].landmark];
        error += (off.x() * off.x() + off.y() * off.y()) / count;
    }
    fit.residual = std::sqrt(error) / scale;
    return fit;
}
