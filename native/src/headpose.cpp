#include "headpose.h"
#include <cmath>
#include <limits>

QVector3D HeadPose::project(const QVector3D &point) const
{
    const auto camera = rotation.rotatedVector(point) + translation;
    if (camera.z() >= -0.01f)
        return { };
    const float invDepth = -1.f / camera.z();
    return { float(center.x() + focal * camera.x() * invDepth),
        float(center.y() - focal * camera.y() * invDepth), invDepth };
}

QVector3D HeadPose::viewDirection(float x, float y) const
{
    return QVector3D(center.x() - x, y - center.y(), focal).normalized();
}

namespace {
std::optional<HeadPose> solvePose(const FacePoints &face, QSize frame, const QQuaternion *given)
{
    // Local centimeters measured from the original eye, nose and mouth attachment
    // matrices. Use a lower mouth weight because lip motion changes its position.
    const std::array<QVector3D, 4> model { { { -3.1, 9, 8.7 }, { 3.1, 9, 8.7 }, { 0, 6.7, 10.8 },
        { 0, 2.8, 10.35 } } };
    // With the rotation given, the head is placed by the eyes alone: their
    // midpoint gives where it is and their distance how far. The nose and mouth
    // sit at different heights on different faces, and would push the head
    // (and whatever is bound to it, glasses for one) up or down with them.
    const std::array<double, 4> weights = given ? std::array<double, 4>{1, 1, 0, 0} : std::array<double, 4>{1, 1, 1, .18};
    const double weightSum = weights[0] + weights[1] + weights[2] + weights[3];
    const std::array<QPointF, 4> observed { .54 * face[36] + .46 * face[39], .54 * face[45] + .46 * face[42],
        face[29], face[66] };
    const auto eyes = observed[1] - observed[0];
    const double span = std::hypot(eyes.x(), eyes.y());
    if (span < 1 || frame.isEmpty())
        return { };
    HeadPose pose { { frame.width() * .5, frame.height() * .5 }, frame.height() * (368.118 / 360.), { },
        { } };
    std::array<QPointF, 4> rays;
    QPointF mean;
    for (int i = 0; i < 4; ++i) {
        const auto pixel = (observed[i] - pose.center) / pose.focal;
        rays[i] = { pixel.x(), -pixel.y() };
        mean += weights[i] * rays[i];
    }
    mean /= weightSum;
    double variance = 0;
    for (int i = 0; i < 4; ++i)
        variance += weights[i] * QPointF::dotProduct(rays[i] - mean, rays[i] - mean);

    // At a fixed rotation the camera ray equations are linear in translation.
    // Eliminate translation analytically, then minimize reprojection error over three angles.
    // With `given`, the rotation is taken as it is and only the translation solved.
    auto fit = [&](QVector3D angles, HeadPose &candidate) {
        candidate.rotation = given ? *given
                                   : QQuaternion::fromAxisAndAngle(0, 0, 1, angles.z())
                                         * QQuaternion::fromAxisAndAngle(0, 1, 0, angles.y())
                                         * QQuaternion::fromAxisAndAngle(1, 0, 0, angles.x());
        QPointF offset;
        double distance = 0;
        for (int i = 0; i < 4; ++i) {
            const auto p = candidate.rotation.rotatedVector(model[i]);
            const auto xy = p.toPointF() + p.z() * rays[i];
            offset += weights[i] * xy;
            distance += weights[i] * QPointF::dotProduct(rays[i] - mean, xy);
        }
        distance /= variance;
        const auto t = mean * distance - offset / weightSum;
        candidate.translation = { float(t.x()), float(t.y()), float(-distance) };
        constexpr double rad = 3.14159265358979323846 / 180.;
        double error
            = std::pow(span * .15 * angles.x() * rad, 2) + std::pow(span * .07 * angles.y() * rad, 2);
        for (int i = 0; i < 4; ++i) {
            const auto screen = candidate.project(model[i]);
            if (screen.z() <= 0)
                return std::numeric_limits<double>::infinity();
            const auto delta = screen.toPointF() - observed[i];
            error += weights[i] * QPointF::dotProduct(delta, delta);
        }
        return error;
    };
    QVector3D angles(0, 0, -qRadiansToDegrees(std::atan2(eyes.y(), eyes.x())));
    double best = fit(angles, pose);
    if (given)
        return std::isfinite(best) ? std::optional<HeadPose>(pose) : std::nullopt;
    for (float step = 12.5; step >= 0.19; step *= .5f) {
        for (int axis = 0; axis < 3; ++axis) {
            const auto start = angles;
            for (float delta : { -step, step }) {
                auto trial = start;
                trial[axis] += delta;
                HeadPose candidate = pose;
                const double err = fit(trial, candidate);
                if (err < best) {
                    best = err;
                    angles = trial;
                    pose = candidate;
                }
            }
        }
    }
    return std::isfinite(best) ? std::optional<HeadPose>(pose) : std::nullopt;
}
} // namespace

namespace {
std::function<std::optional<HeadPose>(const FacePoints &, QSize)> poseSource;
}

void setHeadPoseSource(std::function<std::optional<HeadPose>(const FacePoints &, QSize)> source)
{
    poseSource = std::move(source);
}

std::optional<HeadPose> fourPointHeadPose(const FacePoints &face, QSize frame)
{
    return solvePose(face, frame, nullptr);
}

std::optional<HeadPose> estimateHeadPose(const FacePoints &face, QSize frame)
{
    if (poseSource)
        if (const auto pose = poseSource(face, frame))
            return pose;
    return solvePose(face, frame, nullptr);
}

std::optional<HeadPose> headPoseWithRotation(const FacePoints &face, QSize frame, const QQuaternion &rotation)
{
    return solvePose(face, frame, &rotation);
}
