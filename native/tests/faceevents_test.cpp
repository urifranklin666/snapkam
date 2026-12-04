// The face events decided from tracked measures.
#include "faceevents.h"

#include <cstdio>

static int failures = 0;
static void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

int main()
{
    FaceEventDetector detector;
    FaceMeasures face;
    check(detector.update(face).isEmpty(), "no face, no event");
    face.found = true;
    face.mouth = 0.05;
    check(detector.update(face) == QList<QString>{"FaceFoundEvent"}, "a face found is reported once");
    check(detector.update(face).isEmpty(), "a resting face brings nothing");
    face.mouth = 0.25;
    check(detector.update(face).isEmpty(), "a mouth a little open (speaking) is not yet opened");
    face.mouth = 0.4;
    check(detector.update(face) == QList<QString>{"MouthOpenedEvent"}, "an open mouth is reported");
    face.mouth = 0.25;
    check(detector.update(face).isEmpty(), "it stays open until well closed");
    face.mouth = 0.1;
    check(detector.update(face) == QList<QString>{"MouthClosedEvent"}, "a closed mouth is reported");
    // The network's jaw can open the mouth when the lip gap reads low.
    face.jawOpen = 0.5;
    check(detector.update(face) == QList<QString>{"MouthOpenedEvent"}, "the jaw measure counts too");
    face.jawOpen = 0.05;
    check(detector.update(face) == QList<QString>{"MouthClosedEvent"}, "and closes it again");

    // Brows are judged against the person's own rest, and only on a frontal head.
    face.browsUp = 0.10;
    face.browsDown = 0.05;
    check(detector.update(face).isEmpty(), "the first brows seen are the rest");
    face.browsUp = 0.18;
    check(detector.update(face).isEmpty(), "a little higher is still rest");
    face.browsUp = 0.30;
    face.frontal = false;
    check(detector.update(face).isEmpty(), "brows on a turned head are not judged");
    face.frontal = true;
    check(detector.update(face) == QList<QString>{"BrowsRaisedEvent"}, "raised brows are reported");
    check(detector.update(face).isEmpty(), "once");
    face.browsUp = 0.12;
    check(detector.update(face) == QList<QString>{"BrowsReturnedToNormalEvent"}, "and their return");
    face.browsDown = 0.25;
    check(detector.update(face) == QList<QString>{"BrowsLoweredEvent"}, "lowered brows are reported");
    face.browsDown = 0.05;
    check(detector.update(face) == QList<QString>{"BrowsReturnedToNormalEvent"}, "and their return too");

    face.smile = 0.4;
    check(detector.update(face) == QList<QString>{"SmileStartedEvent"}, "a smile starts");
    face.smile = 0.25;
    check(detector.update(face).isEmpty(), "and holds");
    face.pucker = 0.6;
    face.smile = 0.1;
    check(detector.update(face) == (QList<QString>{"SmileFinishedEvent", "KissStartedEvent"}), "a smile ends and a kiss starts");
    // Losing the face ends what was held.
    face.mouth = 0.5;
    detector.update(face);
    face.found = false;
    const QList<QString> lost = detector.update(face);
    check(lost.value(0) == "FaceLostEvent" && lost.contains("MouthClosedEvent") && lost.contains("KissFinishedEvent"),
          "a lost face is reported and ends what was held");

    // Landmarks: a mouth as wide as it is open, on a frontal face.
    QList<QPointF> points(68, QPointF(0, 0));
    points[60] = {100, 200};
    points[64] = {160, 200};
    points[62] = {130, 185};
    points[66] = {130, 215};
    points[30] = {130, 150};
    points[2] = {60, 160};
    points[14] = {200, 160};
    FaceMeasures measured;
    measureLandmarks(points, measured);
    check(measured.found && std::abs(measured.mouth - 0.5) < 1e-9 && measured.frontal, "the lip gap over the mouth's width, on a frontal face");
    points[30] = {75, 150};
    measureLandmarks(points, measured);
    check(!measured.frontal, "a nose far to one side is a turned head");
    measureLandmarks({}, measured = FaceMeasures());
    check(!measured.found, "no points, no face");

    // A face first seen with its mouth open brings the mouth's event (the original toggles on it:
    // Lens 59919690880); first seen smiling brings none. Closing and reopening does again.
    FaceEventDetector fresh;
    FaceMeasures seen;
    seen.found = true;
    seen.mouth = 0.6;
    seen.smile = 0.8;
    check(fresh.update(seen) == (QList<QString>{"FaceFoundEvent", "MouthOpenedEvent"}), "a mouth open when first seen has opened; a smile has not started");
    check(fresh.update(seen).isEmpty(), "staying that way brings nothing");
    seen.mouth = 0.05;
    seen.smile = 0.05;
    check(fresh.update(seen) == (QList<QString>{"MouthClosedEvent", "SmileFinishedEvent"}), "ending it does");
    seen.mouth = 0.6;
    check(fresh.update(seen) == QList<QString>{"MouthOpenedEvent"}, "and so does starting again");
    // A blink is the mesh network's eye closure crossing a half.
    FaceEventDetector blinks;
    FaceMeasures eyes;
    eyes.found = true;
    eyes.blink = 0.1;
    blinks.update(eyes); // the face found
    check(!blinks.update(eyes).contains("BlinkStartedEvent"), "open eyes bring nothing");
    eyes.blink = 0.8;
    check(blinks.update(eyes).contains("BlinkStartedEvent"), "closed eyes are reported");
    eyes.blink = 0.7;
    check(!blinks.update(eyes).contains("BlinkStartedEvent"), "staying closed brings nothing");
    eyes.blink = 0.2;
    check(blinks.update(eyes).contains("BlinkFinishedEvent"), "open eyes again are reported");
    eyes.blink = -1;
    check(!blinks.update(eyes).contains("BlinkStartedEvent") && !blinks.update(eyes).contains("BlinkFinishedEvent"),
          "a face without the mesh measure says nothing about blinking");
    FaceEventDetector shut;
    seen.mouth = 0.05;
    check(shut.update(seen) == QList<QString>{"FaceFoundEvent"}, "a shut mouth when first seen brings no event");

    if (failures)
        return 1;
    printf("face event tests passed\n");
    return 0;
}
