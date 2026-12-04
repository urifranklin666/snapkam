#include "lenshair.h"

#include <QtGlobal>

int main()
{
    // Resampling keeps the ends and spaces the points evenly along the line.
    const QList<QVector3D> bent{{0, 0, 0}, {0, -3, 0}, {4, -3, 0}};
    const auto seven = resampleStrand(bent, 8);
    if (seven.size() != 8 || (seven.first() - bent.first()).length() > 1e-5f || (seven.last() - bent.last()).length() > 1e-5f)
        qFatal("A resampled strand keeps its ends");
    for (int i = 1; i < 8; ++i) {
        float along = 0;
        for (int k = 1; k <= i; ++k)
            along += (seven[k] - seven[k - 1]).length();
        if (std::abs(along - 7.0f * i / 7) > 0.02f)
            qFatal("Point %d is not evenly spaced: %f", i, along);
    }
    // Cut to half its length, the strand ends halfway along.
    const auto half = resampleStrand(bent, 8, 0.5f);
    if (half.size() != 8 || (half.last() - QVector3D(0.5f, -3, 0)).length() > 1e-4f)
        qFatal("A strand cut to half ends at half its length");
    if (!resampleStrand({{1, 1, 1}}, 5).isEmpty() || !resampleStrand({{1, 1, 1}, {1, 1, 1}}, 5).isEmpty())
        qFatal("A strand without length gives nothing");

    LensHairSettings settings;
    settings.controlVertices = 5;
    settings.instances = 3;
    settings.clumps = 2;
    // Two guides beside the head (the builder keeps hair out of a rough head around the origin).
    const QList<QList<QVector3D>> guides{{{20, 0, 0}, {20, -10, 0}}, {{21, 0, 0}, {21, -10, 0}}};
    const auto meshes = buildHairMeshes(guides, settings);
    // Two guides; for each the guide itself, two beside it and three leaning: six ribbons of five points with two sides.
    if (meshes.size() != 1 || meshes[0]->vertices.size() != 2 * 6 * 5 * 2 * 15 || meshes[0]->colors.size() != 2 * 6 * 5 * 2 * 4 ||
        meshes[0]->indices.size() != 2 * 6 * 4 * 6)
        qFatal("Unexpected size of a small wig");
    const GpuMesh3D &mesh = *meshes[0];
    // The first two vertices: the root, both sides; next point below it; v is 1 at the root.
    if (mesh.colors[0] != -1 || mesh.colors[4] != 1 || mesh.colors[1] != 0 || mesh.vertices[12] != 1 || mesh.vertices[11] != 1 ||
        mesh.vertices[15 + 11] != 0)
        qFatal("The root vertices carry side -1 and 1, distance 0, v 1, u 1 and 0");
    // The first ribbon is the guide itself; the fourth vertex of colour is the strand's number.
    if (mesh.vertices[0] != 20 || mesh.vertices[1] != 0 || mesh.colors[3] != 0 || mesh.colors[5 * 2 * 4 + 3] != 1)
        qFatal("The first ribbon is the guide, and ribbons are numbered");
    if (!(mesh.vertices[5] < mesh.vertices[1]))
        qFatal("The next point lies further down the strand");
    // The last point of the first ribbon: distance 1, v 0, and its "next" is itself.
    const qsizetype tip = 8 * 15;
    if (mesh.colors[8 * 4 + 1] != 1 || mesh.vertices[tip + 12] != 0 || mesh.vertices[tip + 4] != mesh.vertices[tip] ||
        mesh.vertices[tip + 5] != mesh.vertices[tip + 1])
        qFatal("The tip carries distance 1 and v 0");
    // Every strand stays near its guides: within the two guides' span plus a clump radius.
    for (qsizetype v = 0; v + 14 < mesh.vertices.size(); v += 15)
        if (mesh.vertices[v] < 19.0f || mesh.vertices[v] > 22.0f || mesh.vertices[v + 1] > 1.0f || mesh.vertices[v + 1] < -11.0f)
            qFatal("A strand strays: %f %f", mesh.vertices[v], mesh.vertices[v + 1]);
    for (quint16 index : mesh.indices)
        if (index >= mesh.vertices.size() / 15)
            qFatal("An index is out of range");
    // The same settings give the same wig.
    if (buildHairMeshes(guides, settings)[0]->vertices != mesh.vertices)
        qFatal("The wig is not repeatable");
    // A large wig is split so that 16-bit indices suffice.
    settings.controlVertices = 20;
    settings.instances = 64;
    settings.clumps = 16;
    QList<QList<QVector3D>> many;
    for (int i = 0; i < 30; ++i)
        many.append({{20 + float(i), 0, 0}, {20 + float(i), -10, 0}});
    const auto large = buildHairMeshes(many, settings);
    if (large.size() < 2)
        qFatal("A wig of more than 65,536 vertices is split");
    for (const auto &part : large)
        if (part->vertices.size() / 15 > 65536)
            qFatal("A part is too large");
    // Hair without stiffness falls: a strand drawn straight up from the crown ends below its root,
    // and no point of it is inside the head.
    LensHairSettings limp;
    limp.controlVertices = 12;
    limp.instances = 0;
    limp.clumps = 0;
    limp.bendStiffness = 0;
    limp.gravity = QVector3D(0, -10, 0);
    const auto fallen = buildHairMeshes({{{3, 17.6f, 0}, {5, 45, 0}}}, limp);
    const GpuMesh3D &drop = *fallen[0];
    if (!(drop.vertices[(12 * 2 - 1) * 15 + 1] < 17.6f))
        qFatal("Limp hair ends below its root: %f", drop.vertices[(12 * 2 - 1) * 15 + 1]);
    for (qsizetype v = 15 * 2; v + 14 < drop.vertices.size(); v += 15) {
        const QVector3D from = (QVector3D(drop.vertices[v], drop.vertices[v + 1], drop.vertices[v + 2]) - limp.headCentre) /
                               (limp.headRadii + QVector3D(1, 1, 1) * limp.colliderOffset);
        if (from.length() < 0.999f)
            qFatal("A point of the fallen strand is inside the head");
    }
    // Stiff hair under the usual pull keeps its shape within a little.
    LensHairSettings stiff;
    stiff.controlVertices = 5;
    stiff.instances = 0;
    stiff.clumps = 0;
    const auto kept = buildHairMeshes({{{12, 10, 0}, {22, 10, 0}}}, stiff);
    if (std::abs(kept[0]->vertices[(5 * 2 - 1) * 15] - 22) > 1.0f || kept[0]->vertices[(5 * 2 - 1) * 15 + 1] > 10 || kept[0]->vertices[(5 * 2 - 1) * 15 + 1] < 8)
        qFatal("Stiff hair droops only a little: %f %f", kept[0]->vertices[(5 * 2 - 1) * 15], kept[0]->vertices[(5 * 2 - 1) * 15 + 1]);
    // Strands are grown and bent where they are given, then moved to where they are drawn:
    // the same wig, with every point (and its neighbours in the vertex) carried by `place`.
    LensHairSettings moved = stiff;
    moved.place.translate(1, 2, 3);
    moved.place.scale(2);
    const auto placed = buildHairMeshes({{{12, 10, 0}, {22, 10, 0}}}, moved);
    if (placed.size() != 1 || placed[0]->vertices.size() != kept[0]->vertices.size())
        qFatal("A placed wig has the same strands");
    for (qsizetype at = 0; at < kept[0]->vertices.size(); at += 15) {
        for (int slot : {0, 4, 7}) { // the point, the next one, the one before
            const QVector3D was(kept[0]->vertices[at + slot], kept[0]->vertices[at + slot + 1], kept[0]->vertices[at + slot + 2]);
            const QVector3D now(placed[0]->vertices[at + slot], placed[0]->vertices[at + slot + 1], placed[0]->vertices[at + slot + 2]);
            if ((now - (was * 2 + QVector3D(1, 2, 3))).length() > 1e-3f)
                qFatal("A placed wig's points are the bent points, moved");
        }
    }
    if (!buildHairMeshes({}, settings).isEmpty())
        qFatal("No guides, no wig");
    // A guide with no bend stiffness settles: the root stays, every piece keeps its rest
    // length, the chain hangs along gravity, and none of it enters the head.
    LensHairSettings settled;
    settled.gravity = {0, -1, 0};
    settled.bendStiffness = 0;
    settled.preserveStiffness = 0;
    settled.headCentre = {0, 0, 0};
    settled.headRadii = {2, 2, 2};
    settled.colliderOffset = 0;
    QList<QList<QVector3D>> chain{{{0, 5, 0}, {4, 5, 0}, {8, 5, 0}, {12, 5, 0}}};
    settleGuides(chain, settled);
    if ((chain[0].first() - QVector3D(0, 5, 0)).length() > 1e-5f)
        qFatal("A settle keeps the root");
    for (int i = 1; i < chain[0].size(); ++i) {
        if (std::abs((chain[0][i] - chain[0][i - 1]).length() - 4.0f) > 0.05f)
            qFatal("A settle keeps each piece's length: %f", (chain[0][i] - chain[0][i - 1]).length());
        if (!chain[0][i].isNull() && (chain[0][i] - settled.headCentre).length() < 1.99f)
            qFatal("A settle keeps hair out of the head");
    }
    if (chain[0].last().y() >= 4.5f)
        qFatal("A settled chain hangs along gravity");
    return 0;
}
