#pragma once

// A HairVisual: a wig of ribbons grown from a few guide curves.
//
// The scene gives the guides (SplineComponents under an object the HairVisual
// names) and how to multiply them: each guide is repeated `instances` times,
// mixed with neighbouring guides, and each of those is drawn as `clumps`
// ribbons close together. The ribbons are laid out for the Lens's own hair
// shader, which widens each one on the screen: per vertex the point, the
// points after and before it, the side of the ribbon (-1 or 1), how far along
// the strand it is (0 root, 1 tip), and a texture coordinate (u across, v 1
// at the root and 0 at the tip).
//
// **What is the original's and what is not:** the vertex layout and the way
// strands are spread come from the Lens's own shaders (hair_dm_fallback.glsl,
// and hair_complex.glsl, which does the spreading on the graphics card: per
// guide, the guide itself, then `clumps` strands beside it, then `instances`
// strands leaning toward up to two neighbouring guides with some noise; even
// its random numbers are followed). Which two neighbours the client picks is
// not known: the two nearest that pass the settings' limits are taken. The
// client also simulates the hair (gravity, stiffness, collisions); here it
// hangs as the guides were drawn.

#include "gpupass.h"

#include <QList>
#include <QMatrix4x4>
#include <QVector3D>
#include <QtGlobal>
#include <algorithm>
#include <cmath>
#include <memory>

struct LensHairSettings {
    int controlVertices = 20; // points along each strand
    int instances = 15;       // strands per guide that lean toward its neighbours
    float noise = 0.85f;      // how far those are also moved at random
    int clumps = 3;           // strands per guide that stay beside it
    float clumpRadius = 0.5f;
    // What the clump's radius gains toward the tip: below zero, that part of the radius.
    float clumpTipScale = -0.1f;
    float neighborRadius = 4, neighborCos = 0.44f, neighborLength = 17.3f;
    float cut = 1; // the part of each guide's length that is kept, from the root
    // The pull on the hair and how it resists bending. **Not a simulation:** each strand is
    // turned toward the pull, more toward its tip, by an amount that grows with pull * 150 /
    // stiffness and levels off, and hair that turns much is kept out of a rough head. So the usual pull of 1 against a stiffness of 1000 droops the
    // hair a little, a script's +8 or -30 stands it on end, and hair with no stiffness, drawn
    // by its author as straight rays, falls and lies over the head. The 150 and the head's
    // size are chosen by eye on three Lenses (59224420875, 59358780880, 59477390881).
    QVector3D gravity{0, -0.7f, 0};
    float bendStiffness = 1000;
    // The component's own solver settings, as the scene stores them (dumped for 47 captured
    // Lenses in runtime/scratch/tools/hairparams.tsv). The settle reads them per component.
    float stretchStiffness = 0, twistStiffness = 0, collapseStiffness = 0, preserveStiffness = 0;
    float damping = 0, friction = 0;
    bool colliderCollision = true;
    float colliderStiffness = 0, colliderFriction = 0;
    bool strandCollision = false;
    float strandRadius = 0, strandStiffness = 0, strandFriction = 0;
    int solverFrameRate = 30;
    // The head the hair may not enter, in the same space as the guides: an ellipsoid. A Lens's own
    // collider replaces these (the box of its shape); they stand for a Lens that names none.
    QVector3D headCentre{0, 6, -0.8f}, headRadii{8.4f, 10.8f, 10.2f};
    float colliderOffset = 0.8f;
    // A guide that has been relaxed by settleGuides: the strands are grown from it as it
    // stands, without the analytic bend (gravity and the head already had their say).
    bool settled = false;
    // Where the finished strands go: from the head's space, where they are grown and bent, to the space they are drawn in.
    QMatrix4x4 place;
};

// Relax each guide under gravity (which already includes wind) until it stops moving:
// the steady shape the client's hair simulation reaches. The root stays where the author
// put it, distance constraints keep each piece's rest length, `preserveStiffness` pulls
// weakly toward the drawn shape, `bendStiffness` keeps each piece pointing as drawn, and
// the head is an ellipsoid the hair may not enter. No twist, collapse or strand-strand
// collision yet; the judge decides whether those are needed.
inline void settleGuides(QList<QList<QVector3D>> &curves, const LensHairSettings &settings)
{
    const QVector3D gravity = settings.gravity;
    if (gravity.lengthSquared() < 1e-6f)
        return;
    const QVector3D radii = settings.headRadii + QVector3D(1, 1, 1) * settings.colliderOffset;
    const float preserve = std::clamp(settings.preserveStiffness * 0.02f, 0.0f, 0.5f);
    const float bend = settings.bendStiffness > 0 ? std::clamp(settings.bendStiffness / 2000.0f, 0.0f, 0.8f) : 0.0f;
    const float step = 0.02f;
    for (QList<QVector3D> &curve : curves) {
        const int n = curve.size();
        if (n < 2)
            continue;
        const QList<QVector3D> rest = curve;
        QList<float> length(n);
        for (int i = 1; i < n; ++i)
            length[i] = (rest[i] - rest[i - 1]).length();
        for (int iteration = 0; iteration < 120; ++iteration) {
            for (int i = 1; i < n; ++i)
                curve[i] += gravity * step;
            for (int pass = 0; pass < 2; ++pass) {
                for (int i = 1; i < n; ++i) {
                    const QVector3D piece = curve[i] - curve[i - 1];
                    const float len = piece.length();
                    if (len > 1e-6f)
                        curve[i] -= piece * ((len - length[i]) / len);
                }
            }
            if (preserve > 0)
                for (int i = 1; i < n; ++i)
                    curve[i] += (rest[i] - curve[i]) * preserve;
            if (bend > 0)
                for (int i = 1; i < n; ++i) {
                    const QVector3D ideal = curve[i - 1] + (rest[i] - rest[i - 1]).normalized() * length[i];
                    curve[i] += (ideal - curve[i]) * bend * 0.2f;
                }
            if (settings.colliderCollision)
                for (int i = 1; i < n; ++i) {
                    const QVector3D from = (curve[i] - settings.headCentre) / radii;
                    if (from.lengthSquared() < 1.0f && from.lengthSquared() > 1e-6f)
                        curve[i] = settings.headCentre + from.normalized() * radii;
                }
        }
    }
}

// `count` points evenly spaced along a polyline, or along its first `part` (0 to 1).
inline QList<QVector3D> resampleStrand(const QList<QVector3D> &points, int count, float part = 1)
{
    QList<QVector3D> out;
    if (points.size() < 2 || count < 2)
        return out;
    QList<float> lengths{0};
    for (qsizetype i = 1; i < points.size(); ++i)
        lengths.append(lengths.last() + (points[i] - points[i - 1]).length());
    if (!(lengths.last() > 0))
        return out;
    qsizetype segment = 1;
    for (int k = 0; k < count; ++k) {
        const float target = lengths.last() * std::clamp(part, 0.05f, 1.0f) * float(k) / float(count - 1);
        while (segment < points.size() - 1 && lengths[segment] < target)
            ++segment;
        const float span = lengths[segment] - lengths[segment - 1];
        const float within = span > 0 ? (target - lengths[segment - 1]) / span : 0;
        out.append(points[segment - 1] + (points[segment] - points[segment - 1]) * std::clamp(within, 0.0f, 1.0f));
    }
    return out;
}

// The wig as meshes of at most 65,536 vertices each. Vertex colours carry
// (side, distance along the strand, 0, 1); the normal and tangent slots carry
// the next and the previous point.
inline QList<std::shared_ptr<GpuMesh3D>> buildHairMeshes(const QList<QList<QVector3D>> &guideCurves, const LensHairSettings &settings)
{
    QList<std::shared_ptr<GpuMesh3D>> meshes;
    const int n = std::clamp(settings.controlVertices, 2, 64);
    QList<QList<QVector3D>> guides;
    for (const auto &curve : guideCurves) {
        const auto strand = resampleStrand(curve, n, settings.cut);
        if (!strand.isEmpty())
            guides.append(strand);
    }
    if (guides.isEmpty())
        return meshes;
    const auto length = [](const QList<QVector3D> &strand) {
        float total = 0;
        for (qsizetype i = 1; i < strand.size(); ++i)
            total += (strand[i] - strand[i - 1]).length();
        return total;
    };
    // A guide's neighbours: rooted nearby, of similar length, heading the same way. The nearest two are used.
    QList<QList<int>> neighbours(guides.size());
    for (qsizetype a = 0; a < guides.size(); ++a) {
        QList<std::pair<float, int>> near;
        for (qsizetype b = 0; b < guides.size(); ++b) {
            const float apart = (guides[a].first() - guides[b].first()).length();
            if (a == b || apart > settings.neighborRadius || std::abs(length(guides[a]) - length(guides[b])) > settings.neighborLength)
                continue;
            const QVector3D wayA = (guides[a].last() - guides[a].first()).normalized(), wayB = (guides[b].last() - guides[b].first()).normalized();
            if (QVector3D::dotProduct(wayA, wayB) >= settings.neighborCos)
                near.append({apart, int(b)});
        }
        std::sort(near.begin(), near.end());
        for (qsizetype k = 0; k < near.size() && k < 2; ++k)
            neighbours[a].append(near[k].second);
    }
    // The shader's own random number from two numbers.
    const auto rand = [](float x, float y) {
        const double value = std::sin(double(x) * 12.9898 + double(y) * 78.233) * 43758.5453;
        return float(value - std::floor(value));
    };
    std::shared_ptr<GpuMesh3D> mesh;
    const auto ribbon = [&](const QList<QVector3D> &points, float id) {
        if (!mesh || mesh->vertices.size() / 15 + 2 * n > 65536) {
            mesh = std::make_shared<GpuMesh3D>();
            meshes.append(mesh);
        }
        const quint32 first = quint32(mesh->vertices.size() / 15);
        for (int j = 0; j < n; ++j) {
            const QVector3D &point = points[j], &next = points[std::min(j + 1, n - 1)], &previous = points[std::max(j - 1, 0)];
            const float along = float(j) / float(n - 1);
            for (int side = -1; side <= 1; side += 2) {
                mesh->vertices << point.x() << point.y() << point.z() << 1 << next.x() << next.y() << next.z() << previous.x() << previous.y()
                               << previous.z() << 1 << (side < 0 ? 1.0f : 0.0f) << 1 - along << 0 << 0;
                mesh->colors << float(side) << along << 0 << id;
            }
            if (j + 1 < n) {
                const quint32 at = first + quint32(j) * 2;
                mesh->indices << quint16(at) << quint16(at + 1) << quint16(at + 2) << quint16(at + 1) << quint16(at + 3) << quint16(at + 2);
            }
        }
    };
    const int instances = std::clamp(settings.instances, 0, 64), clumps = std::clamp(settings.clumps, 0, 16);
    const int perGuide = 1 + clumps + instances;
    const float total = float(guides.size() * perGuide);
    const float tipTerm = settings.clumpTipScale < 0 ? settings.clumpRadius * settings.clumpTipScale : settings.clumpTipScale;
    for (qsizetype g = 0; g < guides.size(); ++g) {
        for (int k = 0; k < perGuide; ++k) {
            const float id = float(g * perGuide + k);
            const float first = id / total, second = (total - id) / total;
            QVector3D random;
            random.setX(rand(first, first) * 2 - 1);
            random.setY(rand(random.x(), first) * 2 - 1);
            random.setZ(rand(random.x(), random.y()) * 2 - 1);
            QList<QVector3D> points = guides[g];
            const bool leans = k > clumps && !neighbours[g].isEmpty();
            if (leans) {
                // Toward the first neighbour, then from there toward the second, then moved at random.
                const float toFirst = rand(first, second), toSecond = rand(first, first);
                for (int j = 0; j < n; ++j) {
                    QVector3D point = guides[g][j];
                    point += (guides[neighbours[g][0]][j] - point) * toFirst;
                    if (neighbours[g].size() > 1)
                        point += (guides[neighbours[g][1]][j] - point) * toSecond;
                    points[j] = point + random * settings.noise;
                }
            } else if (k > 0) {
                // Beside the guide, by a radius that changes toward the tip.
                for (int j = 0; j < n; ++j)
                    points[j] += random * (settings.clumpRadius + float(j) / float(n - 1) * tipTerm);
            }
            // Turn the strand toward the pull, keeping each piece's length.
            const float pull = settings.gravity.length();
            // The turn levels off: stiff hair never quite lines up with the pull, hair with no stiffness nearly does.
            // A pull far beyond the stiffness (a strong wind) lines it up as well.
            static const float bendScale = qEnvironmentVariableIsSet("SNAPCAM_HAIR_BEND") ? qEnvironmentVariable("SNAPCAM_HAIR_BEND").toFloat() : 1.0f;
            const float strength = pull * 150 * bendScale / std::max(settings.bendStiffness, 1.0f) / 1.2f;
            const float most = settings.bendStiffness <= 1 ? 4.0f : 1.6f + std::min(2.4f, strength);
            const float sway = most * (1 - std::exp(-strength));
            const bool collide = sway >= 0.5f; // hair that keeps its drawn shape was drawn clear of the head
            if (!settings.settled && sway > 0.05f) {
                const QVector3D toward = settings.gravity / pull;
                const QVector3D radii = settings.headRadii + QVector3D(1, 1, 1) * settings.colliderOffset;
                QList<float> pieceLength(n, 0); // what each piece had before the turn
                for (int j = 1; j < n; ++j)
                    pieceLength[j] = (points[j] - points[j - 1]).length();
                QList<QVector3D> bent = points;
                for (int j = 1; j < n; ++j) {
                    const QVector3D piece = points[j] - points[j - 1];
                    const float along = float(j) / float(n - 1);
                    const QVector3D way = (piece.normalized() + toward * sway * (0.3f + along)).normalized();
                    QVector3D point = bent[j - 1] + way * piece.length();
                    // Out of the head: back to its surface, along the line from its middle.
                    const QVector3D from = (point - settings.headCentre) / radii;
                    if (collide && from.lengthSquared() < 1 && from.lengthSquared() > 1e-6f)
                        point = settings.headCentre + from.normalized() * radii;
                    bent[j] = point;
                }
                // Lifting a point onto the head lengthens the piece below it. Two projections
                // put the drawn lengths back, then the head is respected once more.
                for (int pass = 0; pass < 2; ++pass) {
                    for (int j = 1; j < n; ++j) {
                        const QVector3D piece = bent[j] - bent[j - 1];
                        const float len = piece.length();
                        if (len > 1e-6f)
                            bent[j] -= piece * ((len - pieceLength[j]) / len);
                        const QVector3D from = (bent[j] - settings.headCentre) / radii;
                        if (collide && from.lengthSquared() < 1 && from.lengthSquared() > 1e-6f)
                            bent[j] = settings.headCentre + from.normalized() * radii;
                    }
                }
                points = bent;
            }
            for (QVector3D &point : points)
                point = settings.place.map(point);
            ribbon(points, id);
        }
    }
    return meshes;
}
