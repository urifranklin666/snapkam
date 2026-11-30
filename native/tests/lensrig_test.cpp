#include "lensrig.h"

#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}
static bool near(QVector3D a, QVector3D b, float tolerance = 1e-4f)
{
    return (a - b).length() < tolerance;
}

int main()
{
    // Tracks.
    LensRigTrack slide;
    slide.times = {0, 1, 3};
    slide.vectors = {{0, 0, 0}, {10, 0, 0}, {10, 20, 0}};
    check(near(slide.vectorAt(-1), {0, 0, 0}) && near(slide.vectorAt(9), {10, 20, 0}), "outside its keys a track holds its ends");
    check(near(slide.vectorAt(0.5f), {5, 0, 0}) && near(slide.vectorAt(2), {10, 10, 0}), "between keys it moves evenly");
    LensRigTrack turn;
    turn.times = {0, 2};
    turn.rotations = {QQuaternion(), QQuaternion::fromAxisAndAngle(0, 0, 1, 90)};
    check(near(turn.rotationAt(1).rotatedVector({1, 0, 0}), QVector3D(1, 1, 0).normalized()), "rotations turn evenly");

    // A camera with a head below it, a hat on the head, and a spinner beside the camera.
    LensRig rig;
    rig.tracks = {slide, turn};
    LensRigMixer mixer;
    mixer.autoplay = true;
    mixer.clips = {{"wave", 0, 3, 1, 1, false}};
    rig.mixers = {mixer};
    LensRigNode camera, head, hat, spinner, arm;
    camera.position = {0, 0, 40};
    head.parent = 0;
    head.head = true;
    head.position = {5, 5, 5}; // ignored: the tracked head stands in
    hat.parent = 1;
    hat.position = {0, 20, 0};
    hat.scale = {2, 2, 2};
    spinner.position = {100, 0, 0};
    spinner.mixer = 0;
    arm.parent = 3;
    arm.position = {1, 2, 3};
    arm.layers = {{"wave", 0, 1, -1}};
    rig.nodes = {camera, head, hat, spinner, arm};
    const auto rest = rig.matrices(0);
    check(near(rest[0].map(QVector3D(0, 0, 0)), {0, 0, 40}), "a root object is where it is stored");
    check(rest[1].isIdentity(), "a Head starts its own space");
    check(near(rest[2].map(QVector3D(1, 0, 0)), {2, 20, 0}), "objects below a Head are in the head's space");
    check(near(rest[4].map(QVector3D(0, 0, 0)), {100, 0, 0}), "a playing clip replaces the stored position");
    const auto later = rig.matrices(1);
    check(near(later[4].map(QVector3D(0, 0, 0)), {110, 0, 0}), "and moves the object with time");
    check(near(later[4].map(QVector3D(1, 0, 0)) - later[4].map(QVector3D(0, 0, 0)), QVector3D(1, 1, 0).normalized()),
          "rotation tracks turn it");
    check(near(rig.matrices(4)[4].map(QVector3D(0, 0, 0)), {110, 0, 0}), "the clip loops");
    check(rig.animated(), "the rig knows it moves");
    rig.mixers[0].autoplay = false;
    check(near(rig.matrices(1)[4].map(QVector3D(0, 0, 0)), {101, 2, 3}) && !rig.animated(), "a mixer that does not play by itself leaves the rest pose");
    rig.mixers[0].autoplay = true;
    rig.mixers[0].clips[0].layer = "other";
    check(near(rig.matrices(1)[4].map(QVector3D(0, 0, 0)), {101, 2, 3}), "a clip for another layer does not move it");

    // Clips a script drives: they stand where the script has them, whatever the time and whether or not the mixer plays by itself.
    rig.mixers[0].clips[0].layer = "wave";
    rig.mixers[0].autoplay = false;
    rig.mixers[0].clips[0].controlled = true;
    rig.mixers[0].clips[0].position = 0.5f;
    check(near(rig.matrices(7)[4].map(QVector3D(0, 0, 0)), {105, 0, 0}) && rig.animated(), "a driven clip stands at its place in a mixer that does not play by itself");
    rig.mixers[0].clips[0].position = 99;
    check(near(rig.matrices(0)[4].map(QVector3D(0, 0, 0)), {110, 20, 0}), "a place past the clip's end is its end");
    rig.mixers[0].clips[0].weight = 0;
    check(near(rig.matrices(0)[4].map(QVector3D(0, 0, 0)), {101, 2, 3}), "a driven clip without weight leaves the rest pose");
    // A clip the scene switched off is not played by itself, and a playing driven clip goes before a standing one.
    rig.mixers[0].autoplay = true;
    rig.mixers[0].clips[0] = {"wave", 0, 3, 1, 1, false};
    rig.mixers[0].clips[0].disabled = true;
    check(near(rig.matrices(1)[4].map(QVector3D(0, 0, 0)), {101, 2, 3}) && !rig.animated(), "a switched-off clip is not played");
    LensRigClip standing{"wave", 0, 3, 1, 1, false}, moving{"wave", 0, 3, 1, 1, false};
    standing.controlled = true;
    standing.playing = false;
    moving.controlled = true;
    moving.position = 1;
    rig.mixers[0].clips = {standing, moving};
    check(near(rig.matrices(0)[4].map(QVector3D(0, 0, 0)), {110, 0, 0}), "a playing driven clip goes before one that stands still");

    if (failures == 0)
        printf("lens rig tests passed\n");
    return failures ? 1 : 0;
}
