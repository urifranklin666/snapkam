#pragma once

#include <QPointF>
#include <algorithm>
#include <array>
#include <cmath>

// Geometry for following a face from one frame to the next by its own
// landmarks, without dlib, so it can be tested alone.
//
// The landmark predictor wants an upright face in a box like the detector's.
// Between detections that box is rebuilt from the last landmarks: the frame is
// sampled into a square crop in which the face is upright and has a fixed
// size, the predictor runs there, and the points are mapped back.

using Landmarks = std::array<QPointF, 68>;

// Where a face is: the midpoint between the eyes, the tilt of the eye line
// (radians, 0 when level, positive clockwise on screen) and its size, which
// is the eye distance of the face seen from the front.
struct FacePose {
    QPointF center;
    double roll = 0, size = 0;
};

// Eye distance over the distance from the eyes down to the base of the nose.
inline double noseRatio(const Landmarks &points);

// A head turned to the side shows its eyes closer together, but the nose as
// long as before; a head tipped up or down the reverse. With `noseRatio`
// (taken when the face was found, facing the camera) the size is the larger
// of the two measures, so neither movement shrinks it. 0 uses the eyes alone.
inline FacePose facePose(const Landmarks &points, double noseRatio = 0)
{
    QPointF left, right;
    for (int i = 36; i < 42; ++i)
        left += points[i] / 6;
    for (int i = 42; i < 48; ++i)
        right += points[i] / 6;
    const QPointF across = right - left, center = (left + right) / 2, down = points[33] - center;
    return {center, std::atan2(across.y(), across.x()),
            std::max(std::hypot(across.x(), across.y()), noseRatio * std::hypot(down.x(), down.y()))};
}

inline double noseRatio(const Landmarks &points)
{
    const FacePose pose = facePose(points);
    const QPointF down = points[33] - pose.center;
    const double length = std::hypot(down.x(), down.y());
    return length > 0 ? pose.size / length : 0;
}

inline QPointF rotated(QPointF point, double angle)
{
    const double c = std::cos(angle), s = std::sin(angle);
    return {point.x() * c - point.y() * s, point.x() * s + point.y() * c};
}

// A detector box relative to the pose it was found with: its center in the
// face's own axes and its side, both in eye distances. Taken once when a face
// is found, so later boxes sit on the landmarks the way the detector's did.
struct BoxFit {
    QPointF offset;
    double ratio = 0;
};

inline BoxFit fitBox(const FacePose &pose, QPointF boxCenter, double boxSide)
{
    if (pose.size <= 0)
        return {};
    return {rotated(boxCenter - pose.center, -pose.roll) / pose.size, boxSide / pose.size};
}

// Maps points of the upright crop to the frame. The box is centered in the
// crop and `boxSide` crop pixels wide.
struct CropMap {
    QPointF boxCenter; // in the frame
    double roll = 0, scale = 1; // frame pixels per crop pixel
    int size = 0;               // the crop is size x size
    QPointF toImage(QPointF crop) const
    {
        return boxCenter + rotated(crop - QPointF(size / 2.0, size / 2.0), roll) * scale;
    }
};

inline CropMap cropMap(const FacePose &pose, const BoxFit &fit, int cropSize, double boxSide)
{
    return {pose.center + rotated(fit.offset, pose.roll) * pose.size, pose.roll, fit.ratio * pose.size / boxSide, cropSize};
}

// A shape placed in the frame: moved to `center`, scaled and turned.
struct Placement {
    QPointF center;
    double scale = 1, angle = 0;
};

inline QPointF centroid(const Landmarks &points)
{
    QPointF sum;
    for (const QPointF &point : points)
        sum += point;
    return sum / double(points.size());
}

// The placement of `shape` that comes closest to `points` (least squares).
inline Placement fitPlacement(const Landmarks &shape, const Landmarks &points)
{
    const QPointF from = centroid(shape), to = centroid(points);
    double dot = 0, cross = 0, norm = 0;
    for (size_t i = 0; i < shape.size(); ++i) {
        const QPointF a = shape[i] - from, b = points[i] - to;
        dot += a.x() * b.x() + a.y() * b.y();
        cross += a.x() * b.y() - a.y() * b.x();
        norm += a.x() * a.x() + a.y() * a.y();
    }
    if (norm <= 0)
        return {to, 1, 0};
    return {to, std::hypot(dot, cross) / norm, std::atan2(cross, dot)};
}

// Steadies tracked landmarks. The predictor's error differs in every frame
// and from point to point, which shows as a twitching mask. Here the points
// are split into where the whole face is (position, size, tilt: fitted over
// all 68 points, so its noise is small) and the face's own shape (which
// changes only with expression). Each part is held against small changes and
// follows large ones at once.
class FaceSmoother {
public:
    void start(const Landmarks &points)
    {
        shape = points;
        placed = {centroid(points), 1, 0};
        eyes = facePose(points).size;
    }
    // Takes one frame's points. With `snap` the face's place is taken as it is
    // (after a correction). Returns false and changes nothing when the points
    // cannot be this face: the shape is too far off, or the size jumped.
    bool update(const Landmarks &raw, bool snap = false)
    {
        if (eyes <= 0)
            return false;
        const Placement fit = fitPlacement(shape, raw);
        if (fit.scale <= 0)
            return false;
        const QPointF middle = centroid(shape);
        Landmarks own; // the raw points brought back into the shape's frame
        double off = 0;
        for (size_t i = 0; i < raw.size(); ++i) {
            own[i] = middle + rotated(raw[i] - fit.center, -fit.angle) / fit.scale;
            const QPointF step = own[i] - shape[i];
            off += step.x() * step.x() + step.y() * step.y();
        }
        if (!snap && (std::sqrt(off / raw.size()) > 0.25 * eyes || fit.scale > placed.scale * 1.3 || fit.scale < placed.scale / 1.3))
            return false;
        for (size_t i = 0; i < raw.size(); ++i) {
            const QPointF step = own[i] - shape[i];
            shape[i] += step * std::clamp(std::hypot(step.x(), step.y()) / (0.08 * eyes), 0.15, 1.0);
        }
        if (snap) {
            placed = fit;
            return true;
        }
        const double size = eyes * placed.scale;
        const QPointF move = fit.center - placed.center;
        placed.center += move * std::clamp(std::hypot(move.x(), move.y()) / (0.03 * size), 0.25, 1.0);
        const double grow = std::log(fit.scale / placed.scale);
        placed.scale *= std::exp(grow * std::clamp(std::abs(grow) / 0.03, 0.2, 1.0));
        const double turn = std::remainder(fit.angle - placed.angle, 2 * M_PI);
        placed.angle += turn * std::clamp(std::abs(turn) / 0.03, 0.2, 1.0);
        return true;
    }
    Landmarks points() const
    {
        const QPointF middle = centroid(shape);
        Landmarks out;
        for (size_t i = 0; i < shape.size(); ++i)
            out[i] = placed.center + rotated(shape[i] - middle, placed.angle) * placed.scale;
        return out;
    }

private:
    Landmarks shape;  // the face's own shape, in the frame it was found in
    Placement placed; // where that shape is now
    double eyes = 0;  // eye distance when found
};

// ---- The 468-point face mesh model (tools/face_landmarks.py) ----
//
// The model takes a square crop in which the face is upright and fills about
// two thirds, and returns 468 points on the face's surface plus the
// probability that the crop shows a face. It keeps working on a head turned
// far to the side, which the 68-point predictor does not.

using MeshPoints = std::array<QPointF, 468>;

// The square the model is given: its center and side in frame pixels, turned by `angle`.
struct MeshRect {
    QPointF center;
    double side = 0, angle = 0;
    // A point of the `size` x `size` crop (pixel centers at +0.5) in the frame.
    QPointF toImage(QPointF crop, int size) const
    {
        return center + rotated(QPointF(crop.x() / size - 0.5, crop.y() / size - 0.5), angle) * side;
    }
};

// The first square for a face the detector found: its box, grown by half and
// moved up a little, since the detector's box sits low on the face.
inline MeshRect meshRectFromBox(QPointF boxCenter, double boxSide)
{
    return {boxCenter - QPointF(0, 0.1 * boxSide), 1.5 * boxSide, 0};
}

// The square for the next frame, from this frame's points: their box in the
// face's own axes (the line between the outer eye corners is level), grown by half.
inline MeshRect meshRect(const MeshPoints &points)
{
    const QPointF across = points[263] - points[33];
    const double angle = std::atan2(across.y(), across.x());
    double left = 1e30, right = -1e30, top = 1e30, bottom = -1e30;
    for (const QPointF &point : points) {
        const QPointF own = rotated(point, -angle);
        left = std::min(left, own.x()), right = std::max(right, own.x());
        top = std::min(top, own.y()), bottom = std::max(bottom, own.y());
    }
    return {rotated(QPointF((left + right) / 2, (top + bottom) / 2), angle), 1.5 * std::max(right - left, bottom - top), angle};
}

// The 75 points Lens face meshes are built on (68 landmarks, then seven
// toward the hairline), each as a weighted sum of three mesh points. The
// weights sum to 1, so a point rides on the mesh as the head turns. They were
// fitted to where the original client puts these points
// (tools/face_mesh_calibration.py).
struct MeshMapRow {
    int index[3];
    double weight[3];
};

// `model` says whose points the mesh is: 1 the first landmark model's, 2 the first 468 of the
// 478-point model's. The two put the same points of the face a little apart (2% of the eye
// distance on average, 5% at most), so each has its own table, fitted to the same picture.
inline const std::array<MeshMapRow, 75> &meshMap(int model = 1)
{
    static const std::array<MeshMapRow, 75> rows = {{
#include "facemeshmap.inc"
    }};
    static const std::array<MeshMapRow, 75> newer = {{
#include "facemeshmap2.inc"
    }};
    return model == 2 ? newer : rows;
}

inline std::array<QPointF, 75> facePointsFromMesh(const MeshPoints &mesh, int model = 1)
{
    std::array<QPointF, 75> points;
    const auto &rows = meshMap(model);
    for (size_t i = 0; i < points.size(); ++i)
        points[i] = mesh[rows[i].index[0]] * rows[i].weight[0] + mesh[rows[i].index[1]] * rows[i].weight[1] +
                    mesh[rows[i].index[2]] * rows[i].weight[2];
    return points;
}
