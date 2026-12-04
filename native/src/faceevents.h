#pragma once

#include <QList>
#include <QPointF>
#include <QString>

#include <algorithm>
#include <cmath>
#include <utility>

// The face events Lens scripts wait for (mouth opened, brows raised, a smile,
// a kiss, a face found or lost), decided from the tracked face.
//
// The original has its own analyzer for these, whose thresholds were not
// found. The ones here were set on recordings of one person (see "Face
// events" in native/lens-engine.md): they are this engine's, not the
// original's.

// What one frame says about one face.
struct FaceMeasures {
    bool found = false;
    // The gap between the inner lips over the inner mouth's width.
    double mouth = 0;
    // From the face mesh network, when it ran (-1 when it did not): how far the
    // jaw is open, the brows up, the brows down, the mouth smiling, the lips puckered.
    double jawOpen = -1, browsUp = -1, browsDown = -1, smile = -1, pucker = -1;
    // How far the eyes are closed, from the mesh network (EyeBlinkLeft/Right); -1 without it.
    double blink = -1;
    // False when the head is turned so far that brows and mouth corners are not to be trusted.
    bool frontal = true;
};

// Landmark part of the measures, from the 68 points (pixels).
inline void measureLandmarks(const QList<QPointF> &points, FaceMeasures &out)
{
    if (points.size() < 68)
        return;
    const auto apart = [&](int a, int b) { return std::hypot(points[a].x() - points[b].x(), points[a].y() - points[b].y()); };
    const double width = apart(60, 64);
    out.found = true;
    out.mouth = width > 1e-6 ? apart(62, 66) / width : 0;
    // Turned head: the nose tip is much nearer one side of the jaw than the other.
    const double left = apart(30, 2), right = apart(30, 14);
    out.frontal = std::min(left, right) > 0.55 * std::max(left, right);
}

class FaceEventDetector
{
public:
    // The events this frame brings for the face, by name ("MouthOpenedEvent" ...).
    QList<QString> update(const FaceMeasures &face)
    {
        QList<QString> events;
        if (face.found != found) {
            found = face.found;
            events.append(found ? "FaceFoundEvent" : "FaceLostEvent");
            if (!found) {
                // What was held ends with the face.
                if (std::exchange(mouthOpen, false))
                    events.append("MouthClosedEvent");
                if (std::exchange(smiling, false))
                    events.append("SmileFinishedEvent");
                if (std::exchange(kissing, false))
                    events.append("KissFinishedEvent");
                if (std::exchange(brows, 0) != 0)
                    events.append("BrowsReturnedToNormalEvent");
                if (std::exchange(blinking, false))
                    events.append("BlinkFinishedEvent");
            }
        }
        if (!face.found)
            return events;
        // A blink is the mesh network's eye closure crossing a half; the threshold is this
        // engine's, like the other events' (the original's analyzer was not read).
        if (face.blink >= 0) {
            const bool closed = face.blink >= 0.5;
            if (closed != blinking) {
                blinking = closed;
                events.append(closed ? "BlinkStartedEvent" : "BlinkFinishedEvent");
            }
        }
        const double open = std::max(face.mouth, face.jawOpen);
        // A mouth open when the face is first seen has opened: the original toggles on it (Lens
        // 59919690880, captured on an open-mouthed still). A smile then is taken as it is and brings
        // no event (a Lens that answers a smile does not answer the smiling test portrait in the
        // original: Lens 58631250887); kiss and brows likewise, with no example either way.
        if (events.contains("FaceFoundEvent")) {
            mouthOpen = open >= 0.30;
            if (mouthOpen)
                events.append("MouthOpenedEvent");
            smiling = face.smile >= 0.30;
            kissing = face.pucker >= 0.45 && !mouthOpen;
            haveRest = false;
            brows = 0;
            return events;
        }
        // Mouth: the lip gap, or the network's jaw when it says more. Opens at 0.30, closes at 0.18.
        if (!mouthOpen && open >= 0.30) {
            mouthOpen = true;
            events.append("MouthOpenedEvent");
        } else if (mouthOpen && open <= 0.18) {
            mouthOpen = false;
            events.append("MouthClosedEvent");
        }
        if (face.smile >= 0) {
            if (!smiling && face.frontal && face.smile >= 0.30) {
                smiling = true;
                events.append("SmileStartedEvent");
            } else if (smiling && face.smile <= 0.18) {
                smiling = false;
                events.append("SmileFinishedEvent");
            }
        }
        if (face.pucker >= 0) {
            if (!kissing && face.frontal && face.pucker >= 0.45 && !mouthOpen) {
                kissing = true;
                events.append("KissStartedEvent");
            } else if (kissing && face.pucker <= 0.30) {
                kissing = false;
                events.append("KissFinishedEvent");
            }
        }
        // Brows against the person's own resting value, which is followed slowly
        // while the head is frontal and the brows at rest.
        if (face.browsUp >= 0 && face.browsDown >= 0 && face.frontal) {
            if (!haveRest) {
                restUp = face.browsUp;
                restDown = face.browsDown;
                haveRest = true;
            }
            const double up = face.browsUp - restUp, down = face.browsDown - restDown;
            if (brows == 0 && up >= 0.12) {
                brows = 1;
                events.append("BrowsRaisedEvent");
            } else if (brows == 0 && down >= 0.15) {
                brows = -1;
                events.append("BrowsLoweredEvent");
            } else if ((brows == 1 && up <= 0.06) || (brows == -1 && down <= 0.07)) {
                brows = 0;
                events.append("BrowsReturnedToNormalEvent");
            }
            if (brows == 0) {
                restUp += 0.02 * (face.browsUp - restUp);
                restDown += 0.02 * (face.browsDown - restDown);
            }
        }
        return events;
    }
    void reset() { *this = FaceEventDetector(); }

private:
    bool found = false, mouthOpen = false, smiling = false, kissing = false, haveRest = false, blinking = false;
    int brows = 0; // 1 raised, -1 lowered
    double restUp = 0, restDown = 0;
};
