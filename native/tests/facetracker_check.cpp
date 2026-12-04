// Study check for the face tracker, not part of bin/test: it needs the dlib
// landmark model and a picture with one upright face.
//
//   facetracker-check MODEL.dat FACE.png
//
// The picture is shown still, then turned about the face up to 75 degrees and
// back, moved sideways, narrowed (a rough stand-in for turning the head) and
// finally shown still with camera-like noise. The tracked points are compared
// with the first frame's points carried through the same motion. "Shake" is
// how far the points move against the true motion from one frame to the next.
#include "facetrack.h"
#include "facetracker.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QTransform>
#include <cstdio>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc != 3 && argc != 5 && argc != 6) {
        fprintf(stderr, "usage: facetracker-check MODEL.dat FACE.png | FRAMES_DIR [PYTHON face_landmarks.py [face_detector.py]]\n");
        return 2;
    }
    FaceTracker tracker;
    QString error;
    // A directory of recorded camera frames (SNAPCAM_RECORD_FRAMES) is replayed
    // instead, printing what the tracker did with each face.
    if (QFileInfo(argv[2]).isDir()) {
        if (!tracker.load(argv[1], error)) {
            fprintf(stderr, "%s\n", qPrintable(error));
            return 2;
        }
        // With a helper (PYTHON tools/face_landmarks.py), faces are followed with the mesh model.
        if (argc >= 5) {
            tracker.useLandmarkHelper(argv[3], {argv[4], "--serve"});
            if (argc == 6)
                tracker.useFaceDetector(argv[3], {argv[5], "--serve"});
            if (!tracker.landmarkHelperReady(20000)) {
                fprintf(stderr, "The landmark helper did not start.\n");
                return 2;
            }
        }
        const QDir frames(argv[2]);
        int count = 0, withFace = 0;
        for (const QString &name : frames.entryList({"*.jpg", "*.png"}, QDir::Files, QDir::Name)) {
            const QImage frame(frames.filePath(name));
            if (frame.isNull())
                continue;
            ++count;
            withFace += !tracker.locate(frame, 640).isEmpty(); // as the live engine does
            // SNAPCAM_DUMP_MESH=FILE: one line per frame with a face, "name x y ... | extras", the first
            // face's 468 raw points and what the helper said besides. For fitting the point tables.
            static FILE *dump = qEnvironmentVariableIsSet("SNAPCAM_DUMP_MESH") ? fopen(qgetenv("SNAPCAM_DUMP_MESH").constData(), "w") : nullptr;
            const auto meshes = tracker.meshPoints();
            if (dump && !meshes.isEmpty()) {
                fprintf(dump, "%s", qPrintable(name));
                for (const QPointF &point : meshes[0])
                    fprintf(dump, " %.3f %.3f", point.x(), point.y());
                fprintf(dump, " |");
                const auto extras = tracker.meshExtras();
                for (float value : extras.isEmpty() ? QList<float>() : extras[0])
                    fprintf(dump, " %.4f", double(value));
                fprintf(dump, "\n");
                fflush(dump);
            }
            for (const QString &event : tracker.takeEvents())
                printf("%s\n", qPrintable(event));
        }
        printf("%d frames, a face in %d; %s\n", count, withFace, qPrintable(tracker.summary()));
        return 0;
    }
    // A picture with a helper: print the mesh model's raw points and the
    // landmarks taken from them, as JSON, for tools/face_mesh_calibration.py.
    if (argc == 5) {
        const QImage picture(argv[2]);
        if (picture.isNull() || !tracker.load(argv[1], error)) {
            fprintf(stderr, "%s\n", qPrintable(error.isEmpty() ? "Could not read the picture." : error));
            return 2;
        }
        tracker.useLandmarkHelper(argv[3], {argv[4], "--serve"});
        if (!tracker.landmarkHelperReady(20000)) {
            fprintf(stderr, "The landmark helper did not start.\n");
            return 2;
        }
        QList<FacePoints> faces;
        for (int i = 0; i < 30; ++i) // long enough for the points to settle
            faces = tracker.locate(picture, 640);
        const auto mesh = tracker.meshPoints();
        if (faces.size() != 1 || mesh.size() != 1) {
            fprintf(stderr, "Expected one face in the picture.\n");
            return 2;
        }
        printf("{\"mesh\": [");
        for (int i = 0; i < mesh[0].size(); ++i)
            printf("%s[%.3f, %.3f]", i ? ", " : "", mesh[0][i].x(), mesh[0][i].y());
        printf("],\n \"points\": [");
        for (size_t i = 0; i < faces[0].size(); ++i)
            printf("%s[%.3f, %.3f]", i ? ", " : "", faces[0][i].x(), faces[0][i].y());
        printf("]}\n");
        return 0;
    }
    QImage source(argv[2]);
    if (source.isNull() || !tracker.load(argv[1], error)) {
        fprintf(stderr, "%s\n", qPrintable(error.isEmpty() ? "Could not read the picture." : error));
        return 2;
    }
    source = source.scaledToWidth(640, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB888);
    const auto first = tracker.locate(source);
    if (first.size() != 1) {
        fprintf(stderr, "Expected one face in the picture, found %d.\n", int(first.size()));
        return 2;
    }
    Landmarks start;
    std::copy_n(first[0].begin(), 68, start.begin());
    const FacePose pose = facePose(start);
    struct Phase {
        const char *name;
        int frames;
        double degreesPerFrame, pixelsPerFrame;
        double narrowPerFrame = 0;
        int noise = 0; // standard deviation of the noise added to each frame, 0-255
        bool wander = false; // slow drifting about, turning, nearing and narrowing, as a person sitting does
        double restartNarrow = 0; // when set, forget the face and find it anew at this width
    };
    const Phase phases[] = {{"still", 60, 0, 0},      {"tilting to 75 degrees", 75, 1, 0}, {"held at 75 degrees", 30, 0, 0},
                            {"tilting back", 75, -1, 0}, {"tilting fast to -60", 20, -3, 0},  {"back fast", 20, 3, 0},
                            {"moving sideways", 40, 0, 3},
                            {"moving back", 40, 0, -3},
                            {"narrowing to 60%", 40, 0, 0, -0.01},
                            {"held at 60%", 30, 0, 0},
                            {"widening again", 40, 0, 0, 0.01},
                            {"still, noise 4", 90, 0, 0, 0, 4},
                            {"still, noise 10", 90, 0, 0, 0, 10},
                            {"wandering, minute 1", 1800, 0, 0, 0, 6, true},
                            {"wandering, minute 2", 1800, 0, 0, 0, 6, true},
                            {"wandering, minute 3", 1800, 0, 0, 0, 6, true},
                            {"wandering, minute 4", 1800, 0, 0, 0, 6, true},
                            {"still again", 120, 0, 0, 0, 6},
                            // Found while the head is still partly turned, as after a profile.
                            {"found at 70% width", 1, 0, 0, 0, 0, false, 0.7},
                            {"facing again", 30, 0, 0, 0.01},
                            {"then still, noise 6", 300, 0, 0, 0, 6}};
    int clock = 0;
    double zoom = 1;
    double narrow = 1;
    quint32 seed = 12345;
    const auto random = [&] { // roughly normal, from 4 uniform values
        double sum = 0;
        for (int i = 0; i < 4; ++i) {
            seed = seed * 1664525u + 1013904223u;
            sum += (seed >> 8) / double(1 << 24) - 0.5;
        }
        return sum * 1.732;
    };
    double angle = 0, shift = 0;
    int failed = 0;
    for (const Phase &phase : phases) {
        double worst = 0, total = 0, jitter = 0, shake = 0;
        int lost = 0;
        Landmarks previousError{};
        if (phase.restartNarrow > 0) {
            tracker.reset();
            shift = 0, angle = 0, zoom = 1, clock = 0;
            narrow = phase.restartNarrow;
        }
        for (int frame = 0; frame < phase.frames; ++frame) {
            angle += phase.degreesPerFrame;
            shift += phase.pixelsPerFrame;
            narrow += phase.narrowPerFrame;
            if (phase.wander) {
                const double t = ++clock / 30.0;
                shift = 25 * std::sin(t * 0.9) + 8 * std::sin(t * 2.3);
                angle = 12 * std::sin(t * 0.6) + 4 * std::sin(t * 1.7);
                zoom = 1 + 0.12 * std::sin(t * 0.4);
                narrow = 0.9 + 0.1 * std::cos(t * 0.5);
            } else if (phase.noise) {
                shift = 0, angle = 0, zoom = 1, narrow = 1;
            }
            QTransform motion;
            motion.translate(pose.center.x() + shift, pose.center.y());
            motion.rotate(angle);
            motion.scale(narrow * zoom, zoom);
            motion.translate(-pose.center.x(), -pose.center.y());
            QImage moved(source.size(), QImage::Format_RGB888);
            moved.fill(Qt::gray);
            QPainter painter(&moved);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.setTransform(motion);
            painter.drawImage(0, 0, source);
            painter.end();
            if (phase.noise)
                for (int y = 0; y < moved.height(); ++y) {
                    uchar *row = moved.scanLine(y);
                    for (int x = 0; x < moved.width() * 3; ++x)
                        row[x] = uchar(std::clamp(int(row[x] + random() * phase.noise), 0, 255));
                }
            const auto faces = tracker.locate(moved);
            if (faces.isEmpty()) {
                ++lost;
                continue;
            }
            double sum = 0, change = 0;
            for (int i = 0; i < 68; ++i) {
                const QPointF off = faces[0][i] - motion.map(start[i]);
                sum += std::hypot(off.x(), off.y()) / 68;
                // How much the error moves between frames is what shows as shaking.
                const QPointF delta = off - previousError[i];
                change += std::hypot(delta.x(), delta.y()) / 68;
                previousError[i] = off;
            }
            total += sum;
            worst = std::max(worst, sum);
            if (frame > 0) {
                jitter = std::max(jitter, change);
                shake += change;
            }
        }
        const int seen = phase.frames - lost;
        printf("%-22s lost %2d of %2d; error mean %5.1f%% worst %5.1f%%; shake mean %.2f%% worst %.2f%% of the eye distance\n",
               phase.name, lost, phase.frames, seen ? 100 * total / seen / pose.size : 0, 100 * worst / pose.size,
               seen > 1 ? 100 * shake / (seen - 1) / pose.size : 0, 100 * jitter / pose.size);
        failed += lost;
    }
    return failed ? 1 : 0;
}
