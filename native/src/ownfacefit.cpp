#include "ownfacefit.h"

#include <QString>
#include <QStringList>
#include <QtEndian>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstring>

bool readOwnFaceBasis(const QByteArray &data, OwnFaceBasis &basis, QString &error)
{
    basis = {};
    const auto fail = [&](const char *what) {
        error = QStringLiteral("The face basis file is not readable: %1.").arg(QLatin1String(what));
        basis = {};
        return false;
    };
    if (data.size() < 20 || std::memcmp(data.constData(), "SKFB", 4) != 0)
        return fail("no SKFB header");
    const auto number = [&](qsizetype at) { return qFromLittleEndian<quint32>(data.constData() + at); };
    if (number(4) != 1)
        return fail("an unknown version");
    const quint32 points = number(8), expressions = number(12), identities = number(16);
    if (points == 0 || points > 4096 || expressions > 256 || identities > 512)
        return fail("sizes out of range");
    qsizetype at = 20;
    OwnFaceBasis out;
    for (quint32 i = 0; i < expressions; ++i) {
        if (at >= data.size())
            return fail("names cut short");
        const int length = quint8(data[at]);
        if (at + 1 + length > data.size())
            return fail("names cut short");
        out.expressionNames.append(data.mid(at + 1, length));
        at += 1 + length;
    }
    const qsizetype row = qsizetype(points) * 3;
    const qsizetype floats = row * (1 + qsizetype(expressions) + qsizetype(identities));
    if (data.size() - at != floats * 4)
        return fail("the shapes do not fill the file");
    const auto take = [&](std::vector<float> &into, qsizetype count) {
        into.resize(size_t(count));
        for (qsizetype i = 0; i < count; ++i, at += 4) {
            into[size_t(i)] = qFromLittleEndian<float>(data.constData() + at);
            if (!std::isfinite(into[size_t(i)]))
                return false;
        }
        return true;
    };
    if (!take(out.mean, row) || !take(out.expression, row * expressions) || !take(out.identity, row * identities))
        return fail("a number that is not finite");
    out.points = int(points);
    out.expressions = int(expressions);
    out.identities = int(identities);
    basis = std::move(out);
    return true;
}

namespace {

using Vector = std::vector<double>;

// Rotation matrix (rows) of a rotation vector.
std::array<double, 9> rotationOf(const double v[3])
{
    const double angle = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (angle < 1e-12)
        return {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const double x = v[0] / angle, y = v[1] / angle, z = v[2] / angle, c = std::cos(angle), s = std::sin(angle), k = 1 - c;
    return {c + x * x * k, x * y * k - z * s, x * z * k + y * s, y * x * k + z * s, c + y * y * k,
            y * z * k - x * s, z * x * k - y * s, z * y * k + x * s, c + z * z * k};
}

std::array<double, 9> times(const std::array<double, 9> &a, const std::array<double, 9> &b)
{
    std::array<double, 9> out{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            out[size_t(r * 3 + c)] = a[size_t(r * 3)] * b[size_t(c)] + a[size_t(r * 3 + 1)] * b[size_t(3 + c)] + a[size_t(r * 3 + 2)] * b[size_t(6 + c)];
    return out;
}

// Solves the symmetric positive system a x = b (n by n, row major) in place; false when it is not positive.
bool solve(Vector &a, Vector &b, int n)
{
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j <= i; ++j) {
            double sum = a[size_t(i * n + j)];
            for (int k = 0; k < j; ++k)
                sum -= a[size_t(i * n + k)] * a[size_t(j * n + k)];
            if (i == j) {
                if (!(sum > 1e-12))
                    return false;
                a[size_t(i * n + i)] = std::sqrt(sum);
            } else {
                a[size_t(i * n + j)] = sum / a[size_t(j * n + j)];
            }
        }
    }
    for (int i = 0; i < n; ++i) {
        double sum = b[size_t(i)];
        for (int k = 0; k < i; ++k)
            sum -= a[size_t(i * n + k)] * b[size_t(k)];
        b[size_t(i)] = sum / a[size_t(i * n + i)];
    }
    for (int i = n - 1; i >= 0; --i) {
        double sum = b[size_t(i)];
        for (int k = i + 1; k < n; ++k)
            sum -= a[size_t(k * n + i)] * b[size_t(k)];
        b[size_t(i)] = sum / a[size_t(i * n + i)];
    }
    return true;
}

struct Camera {
    double focal, cx, cy;
};

struct Pose {
    std::array<double, 9> r{1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::array<double, 3> t{};
};

// A model point in the camera's space.
inline void placed(const Pose &pose, const double *p, double out[3])
{
    for (int i = 0; i < 3; ++i)
        out[i] = pose.r[size_t(i * 3)] * p[0] + pose.r[size_t(i * 3 + 1)] * p[1] + pose.r[size_t(i * 3 + 2)] * p[2] + pose.t[size_t(i)];
}

// Where a camera-space point lands in the picture, and how that moves with the point (2 by 3).
inline bool seen(const Camera &camera, const double x[3], double at[2], double moves[6])
{
    const double depth = -x[2];
    if (!(depth > 1e-3))
        return false;
    at[0] = camera.cx + camera.focal * x[0] / depth;
    at[1] = camera.cy - camera.focal * x[1] / depth;
    if (moves) {
        moves[0] = camera.focal / depth;
        moves[1] = 0;
        moves[2] = camera.focal * x[0] / (depth * depth);
        moves[3] = 0;
        moves[4] = -camera.focal / depth;
        moves[5] = -camera.focal * x[1] / (depth * depth);
    }
    return true;
}

// Sum of squared picture distances of `shape` under `pose`, or a huge number when a point is behind the camera.
double cost(const Camera &camera, const Pose &pose, const Vector &shape, const QList<QPointF> &points, const Vector &counts)
{
    double total = 0;
    for (qsizetype i = 0; i < points.size(); ++i) {
        double x[3], at[2];
        placed(pose, &shape[size_t(i * 3)], x);
        if (!seen(camera, x, at, nullptr))
            return 1e300;
        total += counts[size_t(i)] * ((at[0] - points[i].x()) * (at[0] - points[i].x()) + (at[1] - points[i].y()) * (at[1] - points[i].y()));
    }
    return total;
}

// Moves the pose to fit `shape` to the points: damped least squares over a turn and a shift.
void fitPose(const Camera &camera, Pose &pose, const Vector &shape, const QList<QPointF> &points, const Vector &counts, int rounds)
{
    double damping = 1e-3;
    double now = cost(camera, pose, shape, points, counts);
    for (int round = 0; round < rounds; ++round) {
        Vector h(36, 0.0), g(6, 0.0);
        for (qsizetype i = 0; i < points.size(); ++i) {
            const double *p = &shape[size_t(i * 3)];
            double x[3], at[2], moves[6];
            placed(pose, p, x);
            if (!seen(camera, x, at, moves))
                return;
            // A small turn w about the camera's axes moves the point by w x (x - t); a shift moves it as it is.
            const double q[3] = {x[0] - pose.t[0], x[1] - pose.t[1], x[2] - pose.t[2]};
            const double turn[9] = {0, q[2], -q[1], -q[2], 0, q[0], q[1], -q[0], 0}; // d(w x q)/dw, rows
            double row[2][6];
            for (int a = 0; a < 2; ++a) {
                for (int k = 0; k < 3; ++k) {
                    row[a][k] = moves[a * 3] * turn[k] + moves[a * 3 + 1] * turn[3 + k] + moves[a * 3 + 2] * turn[6 + k];
                    row[a][3 + k] = moves[a * 3 + k];
                }
            }
            const double off[2] = {points[i].x() - at[0], points[i].y() - at[1]};
            const double count = counts[size_t(i)];
            for (int a = 0; a < 2; ++a)
                for (int r = 0; r < 6; ++r) {
                    g[size_t(r)] += count * row[a][r] * off[a];
                    for (int c = 0; c < 6; ++c)
                        h[size_t(r * 6 + c)] += count * row[a][r] * row[a][c];
                }
        }
        bool moved = false;
        for (int attempt = 0; attempt < 8 && !moved; ++attempt) {
            Vector a = h, b = g;
            for (int k = 0; k < 6; ++k)
                a[size_t(k * 6 + k)] *= 1 + damping;
            if (!solve(a, b, 6)) {
                damping *= 10;
                continue;
            }
            Pose next;
            next.r = times(rotationOf(b.data()), pose.r);
            for (int k = 0; k < 3; ++k)
                next.t[size_t(k)] = pose.t[size_t(k)] + b[size_t(3 + k)];
            const double then = cost(camera, next, shape, points, counts);
            if (then < now) {
                const bool settled = now - then < 1e-9 * now;
                pose = next;
                now = then;
                damping = std::max(damping * 0.3, 1e-9);
                moved = true;
                if (settled)
                    return;
            } else {
                damping *= 10;
            }
        }
        if (!moved)
            return;
    }
}

// Weights of `count` shapes (rows of `shapes`, 3 per point) added to `base` so that the face lands on the
// points: least squares with a pull of `pull` towards `towards`, each weight kept within [low, high].
void fitWeights(const Camera &camera, const Pose &pose, const Vector &base, const float *shapes, int count, const QList<QPointF> &points,
                const Vector &counts, const Vector &towards, double pull, double low, double high, Vector &weights)
{
    const qsizetype n = points.size();
    Vector shape(base);
    for (int k = 0; k < count; ++k)
        if (weights[size_t(k)] != 0)
            for (qsizetype i = 0; i < n * 3; ++i)
                shape[size_t(i)] += weights[size_t(k)] * double(shapes[size_t(k) * size_t(n * 3) + size_t(i)]);
    const size_t wide = size_t(count);
    Vector h(wide * wide, 0.0), g(wide, 0.0), rowU(wide, 0.0), rowV(wide, 0.0);
    for (qsizetype i = 0; i < n; ++i) {
        double x[3], at[2], moves[6];
        placed(pose, &shape[size_t(i * 3)], x);
        if (!seen(camera, x, at, moves))
            return;
        // How the picture point moves with a model-space move: the camera's 2 by 3 times the rotation.
        double m[6];
        for (int a = 0; a < 2; ++a)
            for (int c = 0; c < 3; ++c)
                m[a * 3 + c] = moves[a * 3] * pose.r[size_t(c)] + moves[a * 3 + 1] * pose.r[size_t(3 + c)] + moves[a * 3 + 2] * pose.r[size_t(6 + c)];
        for (int k = 0; k < count; ++k) {
            const float *d = shapes + size_t(k) * size_t(n * 3) + size_t(i * 3);
            rowU[size_t(k)] = m[0] * d[0] + m[1] * d[1] + m[2] * d[2];
            rowV[size_t(k)] = m[3] * d[0] + m[4] * d[1] + m[5] * d[2];
        }
        const double offU = points[i].x() - at[0], offV = points[i].y() - at[1];
        const double counted = counts[size_t(i)];
        for (int r = 0; r < count; ++r) {
            const double u = counted * rowU[size_t(r)], v = counted * rowV[size_t(r)];
            if (u == 0 && v == 0)
                continue;
            g[size_t(r)] += u * offU + v * offV;
            double *into = &h[size_t(r * count)];
            for (int c = 0; c < count; ++c)
                into[c] += u * rowU[size_t(c)] + v * rowV[size_t(c)];
        }
    }
    for (int k = 0; k < count; ++k) {
        h[size_t(k * count + k)] += pull;
        g[size_t(k)] -= pull * (weights[size_t(k)] - towards[size_t(k)]);
    }
    // Within the bounds: one weight at a time, round and round.
    Vector step(size_t(count), 0.0);
    for (int sweep = 0; sweep < 40; ++sweep) {
        double largest = 0;
        for (int k = 0; k < count; ++k) {
            double along = g[size_t(k)];
            const double *row = &h[size_t(k * count)];
            for (int c = 0; c < count; ++c)
                along -= row[c] * step[size_t(c)];
            const double wanted = std::clamp(weights[size_t(k)] + step[size_t(k)] + along / row[k], low, high) - weights[size_t(k)];
            largest = std::max(largest, std::abs(wanted - step[size_t(k)]));
            step[size_t(k)] = wanted;
        }
        if (largest < 1e-5)
            break;
    }
    for (int k = 0; k < count; ++k)
        weights[size_t(k)] += step[size_t(k)];
}

} // namespace

OwnFaceFit fitOwnFace(const OwnFaceBasis &basis, const QList<QPointF> &points, QSize frame, double focal, const std::vector<float> &scores,
                      OwnFaceState *state)
{
    OwnFaceFit fit;
    const int n = basis.points;
    if (basis.isEmpty() || points.size() < n || frame.isEmpty() || !(focal > 0))
        return fit;
    const QList<QPointF> seenPoints = points.size() == n ? points : points.mid(0, n);
    const Camera camera{focal, (frame.width() - 1) / 2.0, (frame.height() - 1) / 2.0};
    // Who it is: forty shapes say enough, and fewer numbers settle sooner.
    const int identities = std::min(basis.identities, 40);
    const int expressions = basis.expressions;
    Vector identity(size_t(identities), 0.0), weights(size_t(expressions), 0.0), prior(size_t(expressions), 0.0);
    if (state && int(state->identity.size()) == identities)
        for (int k = 0; k < identities; ++k)
            identity[size_t(k)] = double(state->identity[size_t(k)]);
    if (int(scores.size()) == expressions)
        for (int k = 0; k < expressions; ++k)
            prior[size_t(k)] = weights[size_t(k)] = std::clamp(double(scores[size_t(k)]), 0.0, 1.0);

    // How much each point counts. The eyes' rings count more, as they do in the original's own
    // head fit (its eyes 0.0315 against 0.0076 to 0.0126 for the rest): the distance between the
    // eyes then says how far the head is, more than the face's outline does, which differs more
    // from person to person. SNAPCAM_BASIS_EYES sets the factor, for fitting it.
    static const double eyes = qEnvironmentVariable("SNAPCAM_BASIS_EYES", "3").toDouble();
    Vector counts(size_t(n), 1.0);
    static const int rings[32] = {33, 7, 163, 144, 145, 153, 154, 155, 133, 173, 157, 158, 159, 160, 161, 246,
                                  263, 249, 390, 373, 374, 380, 381, 382, 362, 398, 384, 385, 386, 387, 388, 466};
    for (int point : rings)
        if (point < n)
            counts[size_t(point)] = eyes;
    const size_t row = size_t(n) * 3;
    Vector person(row), shape(row);
    const auto build = [&] {
        for (size_t i = 0; i < row; ++i)
            person[i] = double(basis.mean[i]);
        for (int k = 0; k < identities; ++k)
            if (identity[size_t(k)] != 0)
                for (size_t i = 0; i < row; ++i)
                    person[i] += identity[size_t(k)] * double(basis.identity[size_t(k) * row + i]);
        shape = person;
        for (int k = 0; k < expressions; ++k)
            if (weights[size_t(k)] != 0)
                for (size_t i = 0; i < row; ++i)
                    shape[i] += weights[size_t(k)] * double(basis.expression[size_t(k) * row + i]);
    };
    build();

    Pose pose;
    if (state && state->placed) {
        pose.r = state->rotation;
        pose.t = state->translation;
    } else {
        // Upright and facing the camera, as far away as its size in the picture says.
        double middle[2] = {0, 0}, modelMiddle[2] = {0, 0};
        for (int i = 0; i < n; ++i) {
            middle[0] += seenPoints[i].x() / n;
            middle[1] += seenPoints[i].y() / n;
            modelMiddle[0] += shape[size_t(i) * 3] / n;
            modelMiddle[1] += shape[size_t(i) * 3 + 1] / n;
        }
        double spread = 0, modelSpread = 0;
        for (int i = 0; i < n; ++i) {
            spread += std::pow(seenPoints[i].x() - middle[0], 2) + std::pow(seenPoints[i].y() - middle[1], 2);
            modelSpread += std::pow(shape[size_t(i) * 3] - modelMiddle[0], 2) + std::pow(shape[size_t(i) * 3 + 1] - modelMiddle[1], 2);
        }
        if (!(spread > 0) || !(modelSpread > 0))
            return fit;
        const double depth = focal / std::sqrt(spread / modelSpread);
        pose.t = {(middle[0] - camera.cx) / focal * depth - modelMiddle[0], -(middle[1] - camera.cy) / focal * depth - modelMiddle[1], -depth};
        // The roll from the eyes' outer corners (points 33 and 263), so a face on its side starts near.
        if (n > 263) {
            const double roll = std::atan2(-(seenPoints[263].y() - seenPoints[33].y()), seenPoints[263].x() - seenPoints[33].x());
            const double about[3] = {0, 0, roll};
            pose.r = rotationOf(about);
        }
    }
    fitPose(camera, pose, shape, seenPoints, counts, 30);

    // How firmly the weights are held. The expressions stay near the scores, which read the face's
    // look better than its outline does; the identity is pulled to the average at first and then
    // to what the frames before made of it, harder the more of them there were.
    double expressionPull = 300.0 * n / 468.0;
    const int known = state ? std::min(state->frames, 60) : 0;
    // SNAPCAM_BASIS_PULLS="identity,expression" scales the two, for fitting them.
    static const QStringList pulls = qEnvironmentVariable("SNAPCAM_BASIS_PULLS").split(',', Qt::SkipEmptyParts);
    static const double identityScale = pulls.size() > 0 ? pulls[0].toDouble() : 1, expressionScale = pulls.size() > 1 ? pulls[1].toDouble() : 1;
    const double identityPull = identityScale * (468.0 + 468.0 * known) * n / 468.0;
    expressionPull *= expressionScale;
    // Without scores there is nothing to stay near: only enough to keep the weights from running off.
    if (int(scores.size()) != expressions)
        expressionPull *= 0.05;
    const Vector zero(size_t(std::max(identities, expressions)), 0.0);
    const Vector heldIdentity = identity;
    // Pose and weights lean on each other, so they take turns until a round no longer helps.
    double before = cost(camera, pose, shape, seenPoints, counts);
    for (int round = 0; round < 12; ++round) {
        if (identities > 0 && known < 60) {
            Vector base(row);
            for (size_t i = 0; i < row; ++i)
                base[i] = shape[i] - (person[i] - double(basis.mean[i])); // the mean and the expressions
            fitWeights(camera, pose, base, basis.identity.data(), identities, seenPoints, counts, known > 0 ? heldIdentity : zero, identityPull, -3, 3,
                       identity);
            build();
        }
        if (expressions > 0) {
            fitWeights(camera, pose, person, basis.expression.data(), expressions, seenPoints, counts, prior, expressionPull, 0, 1, weights);
            build();
        }
        fitPose(camera, pose, shape, seenPoints, counts, 10);
        const double after = cost(camera, pose, shape, seenPoints, counts);
        if (round >= 2 && !(after < before * 0.995))
            break;
        before = after;
    }

    if (!(cost(camera, pose, shape, seenPoints, counts) < 1e200))
        return fit;
    const double total = cost(camera, pose, shape, seenPoints, Vector(size_t(n), 1.0));
    fit.valid = true;
    fit.rotation = pose.r;
    fit.translation = pose.t;
    fit.residual = std::sqrt(total / n);
    fit.weights.assign(weights.begin(), weights.end());
    fit.identity.assign(identity.begin(), identity.end());
    fit.vertices.resize(size_t(n));
    fit.model.resize(size_t(n));
    // The basis says how far each point is; where it is across the picture is the tracker's to say,
    // which followed this face and not a sum of shapes. So each fitted point is moved along the
    // picture to its tracked place, at the depth the fit gave it. SNAPCAM_BASIS_SNAP=0 keeps the
    // fitted shape as it is, for comparing.
    static const bool snap = qEnvironmentVariable("SNAPCAM_BASIS_SNAP", "1") != "0";
    for (int i = 0; i < n; ++i) {
        double x[3];
        placed(pose, &shape[size_t(i) * 3], x);
        if (snap) {
            const double depth = -x[2];
            x[0] = (seenPoints[i].x() - camera.cx) / camera.focal * depth;
            x[1] = -(seenPoints[i].y() - camera.cy) / camera.focal * depth;
        }
        fit.vertices[size_t(i)] = QVector3D(float(x[0]), float(x[1]), float(x[2]));
        // Back to the basis's space: the rotation's transpose.
        const double d[3] = {x[0] - pose.t[0], x[1] - pose.t[1], x[2] - pose.t[2]};
        fit.model[size_t(i)] = QVector3D(float(pose.r[0] * d[0] + pose.r[3] * d[1] + pose.r[6] * d[2]),
                                         float(pose.r[1] * d[0] + pose.r[4] * d[1] + pose.r[7] * d[2]),
                                         float(pose.r[2] * d[0] + pose.r[5] * d[1] + pose.r[8] * d[2]));
    }
    if (state) {
        state->identity = fit.identity;
        state->frames += 1;
        state->placed = true;
        state->rotation = pose.r;
        state->translation = pose.t;
    }
    return fit;
}
