#include "facetracker.h"
#include "ownlandmarks.h"
#include "clientlandmarks.h"
#include "facetrack.h"
#include "pipehelper.h"
#include <QtEndian>
#include <cstring>
#include <QFile>
#ifdef SNAPCAM_DLIB
#include <dlib/image_processing/frontal_face_detector.h>
#include <dlib/image_processing/shape_predictor.h>
#endif

struct FaceTracker::State {
#ifdef SNAPCAM_DLIB
    // A face being followed.
    struct Track {
        FaceSmoother smoother; // gives the steadied points, in frame pixels
        BoxFit fit;
        double nose = 0; // noseRatio when found
        int unseen = 0; // frames since the detector last confirmed the face
    };
    dlib::frontal_face_detector detector = dlib::get_frontal_face_detector();
    dlib::shape_predictor predictor;
    std::vector<Track> tracks;
    dlib::array2d<unsigned char> gray, crop, small;
    // Faces followed with the mesh model.
    struct MeshTrack {
        MeshPoints mesh;       // last raw points, for the next frame's square
        FaceSmoother smoother; // steadies the 68 landmarks taken from them
        std::array<QPointF, 7> forehead; // the seven further points, steadied with their neighbours
        int lostFor = 0;       // frames since the model last saw the face; 0 while followed
        int seenAgain = 0;     // good frames in a row while lost
        std::vector<float> extra; // what the helper said besides the points (FaceTracker::meshExtras)
        std::array<QPointF, 68> clientPoints; // the client's own landmarks of the last frame, when it gave any
        bool clientFollows = false;
    };
    ClientLandmarks client; // the original's landmark stage, when its file was given
    QImage clientFrame;     // this frame in the client's grey
    int clientLooks = 0, clientUnsure = 0;
    std::vector<MeshTrack> meshTracks;
    PipeHelper helper;
    PipeHelper finder; // tools/face_detector.py, when used
    bool meshInUse = false;
    int meshExtra = 0;              // numbers the helper sends after each answer's points and score
    int meshModel = 1;              // whose points the helper sends (facetrack.h, meshMap)
    OwnLandmarkMap ownMap;          // ownlandmarks.h; used when valid
    std::vector<float> lastExtra;   // those of the last answer, iris points already in frame pixels
    std::vector<dlib::rectangle> searchBoxes(const QImage &gray, int searchWidth);
    void takeMesh(MeshTrack &track, const MeshPoints &mesh, bool fresh);
    QList<FacePoints> locateMesh(const QImage &frame, const QImage &gray, int searchWidth, int number);
    int frameNumber = 0;
    int found = 0, dropped = 0, corrections = 0, refused = 0;
    QStringList events;
    void note(const QString &text)
    {
        if (events.size() < 200)
            events.append(QStringLiteral("frame %1: ").arg(frameNumber - 1) + text);
    }
    QSize size;
#endif
};

FaceTracker::FaceTracker() = default;
FaceTracker::~FaceTracker() = default;

bool FaceTracker::load(const QString &path, QString &error)
{
#ifdef SNAPCAM_DLIB
    try {
        auto candidate = std::make_unique<State>();
        dlib::deserialize(QFile::encodeName(path).toStdString()) >> candidate->predictor;
        if (candidate->predictor.num_parts() != 68) {
            error = QStringLiteral("Expected a 68-landmark dlib predictor.");
            return false;
        }
        state = std::move(candidate);
        return true;
    } catch (const std::exception &exception) {
        error = QString::fromLocal8Bit(exception.what());
        return false;
    }
#else
    Q_UNUSED(path);
    error = QStringLiteral("This build requires dlib for face tracking.");
    return false;
#endif
}

void FaceTracker::reset()
{
#ifdef SNAPCAM_DLIB
    if (state) {
        state->tracks.clear();
        state->meshTracks.clear();
        state->frameNumber = 0;
    }
#endif
}

#ifdef SNAPCAM_DLIB
namespace {
const int cropSize = 256;   // the upright crop a followed face is sampled into
const int cropBox = 128;    // side of the face box inside it
const int checkEvery = 4;   // frames between checks that a followed face is still a face
const int dropAfter = 12;   // frames without the detector confirming a face before it is dropped
const int searchEvery = 30; // frames between searches for a further face
const int maxFaces = 2;
const double refit = 0.2;   // how far a check moves the box toward the detector's

Landmarks landmarks(const dlib::full_object_detection &shape)
{
    Landmarks points;
    for (int i = 0; i < 68; ++i)
        points[i] = QPointF(shape.part(i).x(), shape.part(i).y());
    return points;
}

// Bilinear sample of the frame into the upright crop. Outside the frame the edge repeats.
void sampleCrop(const dlib::array2d<unsigned char> &image, const CropMap &map, dlib::array2d<unsigned char> &crop)
{
    crop.set_size(map.size, map.size);
    const int w = image.nc(), h = image.nr();
    const QPointF origin = map.toImage({0, 0});
    const QPointF dx = map.toImage({1, 0}) - origin, dy = map.toImage({0, 1}) - origin;
    for (int y = 0; y < map.size; ++y) {
        QPointF at = origin + dy * y;
        for (int x = 0; x < map.size; ++x, at += dx) {
            const double fx = std::clamp(at.x(), 0.0, w - 1.0), fy = std::clamp(at.y(), 0.0, h - 1.0);
            const int x0 = int(fx), y0 = int(fy), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
            const double tx = fx - x0, ty = fy - y0;
            crop[y][x] = static_cast<unsigned char>(
                (image[y0][x0] * (1 - tx) + image[y0][x1] * tx) * (1 - ty) + (image[y1][x0] * (1 - tx) + image[y1][x1] * tx) * ty + 0.5);
        }
    }
}

const double findScore = 0.5;  // face probability needed to start following with the mesh model
const double keepScore = 0.35; // and to go on following
// A found face's points have settled when a further look moves them by less than this part of the square's side (root mean square).
const double settledWithin = 0.0003;
const int retryFor = 90;       // frames a lost face is looked for where it was last seen
const int returnAfter = 3;     // good frames in a row before a lost face counts as back

// The 75 points Lens face meshes use: the 68 landmarks, and seven toward the
// hairline extended from the jaw and brows.
FacePoints withForehead(const Landmarks &landmarks)
{
    FacePoints points;
    std::copy(landmarks.begin(), landmarks.end(), points.begin());
    const QPointF up = (points[27] - points[8]) * 0.48;
    const int anchors[] = { 0, 17, 19, 27, 24, 26, 16 };
    for (int i = 0; i < 7; ++i) {
        const QPointF base = i == 3 ? (points[19] + points[24]) * 0.5 : points[anchors[i]];
        points[68 + i] = base + up * ((i == 0 || i == 6) ? 0.55 : 1.0);
    }
    return points;
}
} // namespace

// Takes this frame's mesh into a track. With `fresh` the track starts anew.
void FaceTracker::State::takeMesh(MeshTrack &track, const MeshPoints &mesh, bool fresh)
{
    track.mesh = mesh;
    track.extra = lastExtra;
    // Our own map where its file was given (the newer mesh model's points only), else the table.
    // Not beside the original's landmark stage: what that stage starts from stays as it was.
    auto all = ownMap.valid && meshModel == 2 && !client.valid ? ownFacePoints(ownMap, mesh) : facePointsFromMesh(mesh, meshModel);
    // With the original's landmark stage the 68 points are its own: it looks at the face where
    // it found it the frame before (a new face where our points have it, three looks to settle),
    // and its points stand when it is as sure as the client asks (0.961). Under that it looks
    // once more from our points, and failing that ours stand for this frame.
    if (client.valid && !clientFrame.isNull()) {
        std::array<QPointF, 68> ours, points;
        std::copy_n(all.begin(), 68, ours.begin());
        const bool carried = !fresh && track.clientFollows;
        points = carried ? track.clientPoints : ours;
        double confidence = 0;
        QString error;
        bool ok = true;
        for (int look = 0; ok && look < (carried ? 1 : 3); ++look)
            ok = clientLandmarkStep(client, clientFrame, clientShape(client, points), points, confidence, error);
        if (ok && confidence < 0.961 && carried) {
            points = ours;
            for (int look = 0; ok && look < 3; ++look)
                ok = clientLandmarkStep(client, clientFrame, clientShape(client, points), points, confidence, error);
        }
        ++clientLooks;
        track.clientFollows = ok && confidence >= 0.961;
        if (track.clientFollows) {
            track.clientPoints = points;
            std::copy(points.begin(), points.end(), all.begin());
            static const bool ownForehead = qEnvironmentVariable("SNAPCAM_FOREHEAD") == "own";
            if (!ownForehead) {
                const auto forehead = clientForehead(points);
                std::copy(forehead.begin(), forehead.end(), all.begin() + 68);
            }
        } else {
            ++clientUnsure;
        }
    }
    Landmarks raw;
    std::copy_n(all.begin(), 68, raw.begin());
    if (fresh) {
        track.smoother.start(raw);
    } else if (!track.smoother.update(raw)) {
        // The model's own probability decides whether this is the face, so
        // points the smoother finds unlikely are taken as they are.
        ++refused;
        track.smoother.update(raw, true);
    }
    // The forehead points lie outside the mesh and are extrapolated from it.
    // Each takes the correction the smoother made to the landmark below it.
    const Landmarks steady = track.smoother.points();
    static const int below[7] = {0, 17, 19, 27, 24, 26, 16};
    for (int i = 0; i < 7; ++i)
        track.forehead[i] = all[68 + i] + (steady[below[i]] - raw[below[i]]);
}

std::vector<dlib::rectangle> FaceTracker::State::searchBoxes(const QImage &grayImage, int searchWidth)
{
    std::vector<dlib::rectangle> boxes;
    if (searchWidth > 0 && searchWidth < grayImage.width()) {
        const QImage reducedImage = grayImage.scaledToWidth(searchWidth, Qt::SmoothTransformation);
        small.set_size(reducedImage.height(), reducedImage.width());
        for (int y = 0; y < reducedImage.height(); ++y)
            std::copy_n(reducedImage.constScanLine(y), reducedImage.width(), &small[y][0]);
        const double up = double(grayImage.width()) / reducedImage.width();
        for (const auto &found : detector(small))
            boxes.emplace_back(long(found.left() * up), long(found.top() * up), long(found.right() * up),
                               long(found.bottom() * up));
    } else {
        boxes = detector(gray);
    }
    std::stable_sort(boxes.begin(), boxes.end(), [](const auto &a, const auto &b) { return a.area() > b.area(); });
    return boxes;
}

// Following with the mesh model. The detector finds a face; from then on each
// frame's square comes from the last frame's points, and the model's own face
// probability says whether the face is still there. No frontal view is needed
// to keep a face, only to find it.
QList<FacePoints> FaceTracker::State::locateMesh(const QImage &frame, const QImage &grayImage, int searchWidth, int number)
{
    clientFrame = client.valid ? clientGray(frame) : QImage();
    const int side = helper.header().at(0);
    const QImage rgb = frame.convertToFormat(QImage::Format_RGB888);
    const int w = rgb.width(), h = rgb.height();
    QByteArray request(side * side * 3, Qt::Uninitialized);
    // Runs the model on the square `rect`. False when the helper failed.
    const auto infer = [&](const MeshRect &rect, MeshPoints &points, double &score) {
        const QPointF origin = rect.toImage({0.5, 0.5}, side);
        const QPointF dx = rect.toImage({1.5, 0.5}, side) - origin, dy = rect.toImage({0.5, 1.5}, side) - origin;
        uchar *out = reinterpret_cast<uchar *>(request.data());
        for (int y = 0; y < side; ++y) {
            QPointF at = origin + dy * y;
            for (int x = 0; x < side; ++x, at += dx, out += 3) {
                const double fx = std::clamp(at.x(), 0.0, w - 1.0), fy = std::clamp(at.y(), 0.0, h - 1.0);
                const int x0 = int(fx), y0 = int(fy), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
                const double tx = fx - x0, ty = fy - y0;
                const uchar *top = rgb.constScanLine(y0), *bottom = rgb.constScanLine(y1);
                for (int c = 0; c < 3; ++c)
                    out[c] = static_cast<uchar>((top[x0 * 3 + c] * (1 - tx) + top[x1 * 3 + c] * tx) * (1 - ty) +
                                                (bottom[x0 * 3 + c] * (1 - tx) + bottom[x1 * 3 + c] * tx) * ty + 0.5);
            }
        }
        QByteArray answer;
        if (!helper.exchange(request, answer, (468 * 3 + 1 + meshExtra) * 4, 250))
            return false;
        const auto value = [&](int index) { return double(qFromLittleEndian<float>(answer.constData() + index * 4)); };
        for (int i = 0; i < 468; ++i)
            points[i] = rect.toImage({value(i * 3), value(i * 3 + 1)}, side);
        score = value(468 * 3);
        // Expression scores as they are, then pairs of crop coordinates (the irises).
        lastExtra.assign(size_t(meshExtra), 0.0f);
        for (int i = 0; i < meshExtra; ++i)
            lastExtra[size_t(i)] = float(value(468 * 3 + 1 + i));
        for (int i = meshExpressionScores; i + 1 < meshExtra; i += 2) {
            const QPointF at = rect.toImage({lastExtra[size_t(i)], lastExtra[size_t(i + 1)]}, side);
            lastExtra[size_t(i)] = float(at.x());
            lastExtra[size_t(i + 1)] = float(at.y());
        }
        return true;
    };
    const auto failed = [&] {
        meshInUse = false;
        meshTracks.clear();
        return QList<FacePoints>();
    };

    int live = 0;
    for (size_t index = 0; index < meshTracks.size();) {
        auto &track = meshTracks[index];
        MeshPoints points;
        double score = 0;
        if (!infer(meshRect(track.mesh), points, score))
            return failed();
        if (track.lostFor > 0) {
            // A face turned too far away usually turns back where it was. Looking
            // there with the model brings it back at once; the detector would
            // need a frontal view and takes a second or two.
            // One good frame is not enough: a face half covered by a hand passes
            // now and then, and the mask would flicker. While the good frames
            // add up, the square follows the face.
            MeshPoints again;
            if (score >= findScore && infer(meshRect(points), again, score) && score >= findScore) {
                track.mesh = again;
                if (++track.seenAgain >= returnAfter) {
                    takeMesh(track, again, true);
                    track.lostFor = 0;
                    track.seenAgain = 0;
                    ++found;
                    note(QStringLiteral("face %1 back where it was lost, face probability %2").arg(index).arg(score, 0, 'f', 2));
                }
            } else if (!meshInUse) {
                return failed();
            } else {
                track.seenAgain = 0;
                if (++track.lostFor > retryFor) {
                    meshTracks.erase(meshTracks.begin() + index);
                    continue;
                }
            }
            live += track.lostFor == 0;
            ++index;
            continue;
        }
        if (score < keepScore) {
            ++dropped;
            note(QStringLiteral("face %1 dropped: face probability %2").arg(index).arg(score, 0, 'f', 2));
            track.lostFor = 1;
            ++index;
            continue;
        }
        takeMesh(track, points, false);
        ++live;
        ++index;
    }

    const bool search = live == 0 ? number % checkEvery == 0 : live < maxFaces && number % searchEvery == 0;
    if (search) {
        // Where to look for new faces: from the detector helper when there is
        // one, otherwise from dlib's detector.
        struct Candidate {
            QPointF center;
            double side;
            MeshRect rect;
        };
        std::vector<Candidate> candidates;
        bool asked = false;
        if (finder.started() && finder.ready() && finder.header().size() == 2 && finder.header().at(0) > 0 &&
            finder.header().at(0) <= 1024 && finder.header().at(1) > 0 && finder.header().at(1) <= 16) {
            const int size = finder.header().at(0), count = finder.header().at(1);
            // The picture is scaled to fit the detector's square and centered on black.
            const QImage fitted = rgb.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            const int left = (size - fitted.width()) / 2, top = (size - fitted.height()) / 2;
            QByteArray picture(size * size * 3, '\0');
            for (int y = 0; y < fitted.height(); ++y)
                memcpy(picture.data() + ((top + y) * size + left) * 3, fitted.constScanLine(y), size_t(fitted.width()) * 3);
            QByteArray answer;
            if (finder.exchange(picture, answer, qsizetype(count) * 9 * 4, 250)) {
                asked = true;
                const double up = double(w) / fitted.width();
                const auto value = [&](int index) { return double(qFromLittleEndian<float>(answer.constData() + index * 4)); };
                for (int i = 0; i < count; ++i) {
                    if (value(i * 9 + 8) < findScore)
                        continue;
                    const auto point = [&](int at) {
                        return QPointF((value(i * 9 + at) - left) * up, (value(i * 9 + at + 1) - top) * up);
                    };
                    const double boxSide = std::max(value(i * 9 + 2), value(i * 9 + 3)) * up;
                    const QPointF eyes = point(6) - point(4); // from the person's right eye to the left: left to right in the picture
                    candidates.push_back({point(0), boxSide, MeshRect{point(0), 1.5 * boxSide, std::atan2(eyes.y(), eyes.x())}});
                }
            } else {
                note(QStringLiteral("the face detector helper failed; finding faces with dlib"));
            }
        }
        if (!asked)
            for (const auto &found : searchBoxes(grayImage, searchWidth)) {
                const QPointF boxCenter((found.left() + found.right()) / 2.0, (found.top() + found.bottom()) / 2.0);
                const double boxSide = (found.width() + found.height()) / 2.0;
                candidates.push_back({boxCenter, boxSide, meshRectFromBox(boxCenter, boxSide)});
            }
        for (const Candidate &candidate : candidates) {
            if (live >= maxFaces)
                break;
            const QPointF center = candidate.center;
            const double boxSide = candidate.side;
            bool known = false;
            for (const auto &track : meshTracks) {
                const QPointF apart = centroid(track.smoother.points()) - center;
                known = known || (track.lostFor == 0 && std::hypot(apart.x(), apart.y()) < boxSide * 0.6);
            }
            if (known)
                continue;
            // The detector's box only starts things off: the model is run on
            // it, and again on the square its own points give.
            MeshTrack track;
            double score = 0;
            if (!infer(candidate.rect, track.mesh, score))
                return failed();
            if (score < findScore)
                continue;
            if (!infer(meshRect(track.mesh), track.mesh, score))
                return failed();
            if (score < findScore)
                continue;
            // The points depend a little on the square they were looked for in, and the
            // next square on the points: followed over frames they settle somewhere else
            // than where the detector's box started them (on the test portrait the gap
            // between the lips went from 20 to 23.6 pixels over three frames, and the
            // smoother spread that over twenty). The settling is done here, before the
            // face is first reported, so that a face is the same on its first frame as
            // on its hundredth. SNAPCAM_MESH_SETTLE=0 leaves it out.
            static const int settleTurns = qEnvironmentVariableIsSet("SNAPCAM_MESH_SETTLE") ? qEnvironmentVariableIntValue("SNAPCAM_MESH_SETTLE") : 8;
            for (int turn = 0; turn < settleTurns; ++turn) {
                const MeshRect rect = meshRect(track.mesh);
                MeshPoints next;
                double nextScore = 0;
                if (!infer(rect, next, nextScore))
                    return failed();
                if (nextScore < findScore)
                    break;
                double moved = 0;
                for (size_t i = 0; i < next.size(); ++i) {
                    const QPointF step = next[i] - track.mesh[i];
                    moved += step.x() * step.x() + step.y() * step.y();
                }
                moved = std::sqrt(moved / next.size());
                track.mesh = next;
                score = nextScore;
                if (moved < settledWithin * rect.side)
                    break;
            }
            takeMesh(track, MeshPoints(track.mesh), true);
            // A face found by the detector replaces the lost ones still being looked for.
            meshTracks.erase(std::remove_if(meshTracks.begin(), meshTracks.end(), [](const MeshTrack &old) { return old.lostFor > 0; }),
                             meshTracks.end());
            meshTracks.push_back(track);
            ++live;
            ++this->found;
            note(QStringLiteral("face %1 found by %6: box center %2,%3 side %4, face probability %5")
                     .arg(meshTracks.size() - 1).arg(center.x(), 0, 'f', 0).arg(center.y(), 0, 'f', 0).arg(boxSide, 0, 'f', 0)
                     .arg(score, 0, 'f', 2)
                     .arg(asked ? "the detector helper" : "dlib"));
        }
    }

    QList<FacePoints> faces;
    for (const auto &track : meshTracks)
        if (track.lostFor == 0) {
            FacePoints points;
            const Landmarks steady = track.smoother.points();
            std::copy(steady.begin(), steady.end(), points.begin());
            std::copy(track.forehead.begin(), track.forehead.end(), points.begin() + 68);
            faces.append(points);
        }
    return faces;
}
#endif

// A face is found by the detector, which only sees upright faces and whose
// box shifts a little from frame to frame. Once found it is followed by its
// own landmarks instead (see facetrack.h): steadier, and a tilted head stays
// tracked. Every few frames the detector looks at the upright crop to confirm
// a face is still there.
QList<FacePoints> FaceTracker::locate(const QImage &frame, int searchWidth)
{
    QList<FacePoints> faces;
#ifdef SNAPCAM_DLIB
    if (!state || frame.isNull())
        return faces;
    if (frame.size() != state->size) {
        reset();
        state->size = frame.size();
    }
    QImage gray = frame.convertToFormat(QImage::Format_Grayscale8);
    auto &image = state->gray;
    image.set_size(gray.height(), gray.width());
    for (int y = 0; y < gray.height(); ++y)
        std::copy_n(gray.constScanLine(y), gray.width(), &image[y][0]);

    auto &tracks = state->tracks;
    const int number = state->frameNumber++;
    // The mesh model takes over once its helper has started, and hands back if it fails.
    if (!state->meshInUse && state->helper.started() && state->helper.ready()) {
        // "SIZE 468", or "SIZE 468 EXTRA [MODEL]" from a helper that also reads expressions and irises.
        const QList<int> &said = state->helper.header();
        state->meshInUse = (said.size() == 2 || ((said.size() == 3 || said.size() == 4) && said.at(2) >= 0 && said.at(2) <= 512)) &&
                           said.at(0) > 0 && said.at(0) <= 1024 && said.at(1) == 468 &&
                           (said.size() < 4 || said.at(3) == 1 || said.at(3) == 2);
        state->meshExtra = state->meshInUse && said.size() >= 3 ? said.at(2) : 0;
        state->meshModel = state->meshInUse && said.size() == 4 ? said.at(3) : 1;
        if (state->meshInUse) {
            tracks.clear();
            state->note(QStringLiteral("following faces with the mesh model"));
        } else {
            state->helper.stop();
        }
    }
    if (state->meshInUse) {
        const QList<FacePoints> found = state->locateMesh(frame, gray, searchWidth, number);
        if (state->meshInUse)
            return found;
        state->note(QStringLiteral("the mesh model's helper failed; back to the 68-point predictor"));
    }
    const dlib::rectangle box(cropSize / 2 - cropBox / 2, cropSize / 2 - cropBox / 2, cropSize / 2 + cropBox / 2 - 1,
                              cropSize / 2 + cropBox / 2 - 1);
    for (size_t index = 0; index < tracks.size();) {
        auto &track = tracks[index];
        const FacePose pose = facePose(track.smoother.points(), track.nose);
        const CropMap map = cropMap(pose, track.fit, cropSize, cropBox);
        sampleCrop(image, map, state->crop);
        // Looks for the face in the crop. When found, `seen` is the detector's
        // box, and the track's box fit moves toward it (all the way with
        // `whole`): the fit taken when the face was found may have been of a
        // turned or tipped head, and would otherwise stay wrong.
        dlib::rectangle seen;
        const auto detect = [&](bool whole) {
            for (const auto &candidate : state->detector(state->crop)) {
                if (!candidate.contains(dlib::point(cropSize / 2, cropSize / 2)))
                    continue;
                seen = candidate;
                const double side = (seen.width() + seen.height()) / 2.0;
                const dlib::point middle = dlib::center(seen);
                // The detector's box should be the one the crop was built around.
                // When it is clearly not, the track has slipped.
                const bool slipped = side > cropBox * 1.3 || side < cropBox / 1.3 ||
                                     std::abs(middle.x() - cropSize / 2) > cropBox * 0.2 ||
                                     std::abs(middle.y() - cropSize / 2) > cropBox * 0.2;
                const BoxFit now = fitBox(pose, map.toImage(QPointF(middle.x(), middle.y())), side * map.scale);
                const double weight = whole || slipped ? 1.0 : refit;
                track.fit.offset += (now.offset - track.fit.offset) * weight;
                track.fit.ratio += (now.ratio - track.fit.ratio) * weight;
                return slipped ? 2 : 1;
            }
            return 0;
        };
        const auto predict = [&](const dlib::rectangle &in) {
            Landmarks raw = landmarks(state->predictor(state->crop, in));
            for (auto &point : raw)
                point = map.toImage(point);
            return raw;
        };
        // Faces take turns being checked, so the cost spreads over frames.
        const bool scheduled = (number + int(index)) % checkEvery == 0;
        int found = scheduled ? detect(false) : -1; // -1: not looked
        bool accepted = found == 2 ? track.smoother.update(predict(seen), true) : track.smoother.update(predict(box));
        if (!accepted) {
            // The points cannot be this face. Ask the detector at once, and
            // start again from its box when it sees the face.
            ++state->refused;
            state->note(QStringLiteral("face %1 points refused").arg(index));
            if (found < 0)
                found = detect(true);
            if (found > 0)
                accepted = track.smoother.update(predict(seen), true);
        }
        state->corrections += found == 2 || (found > 0 && !accepted);
        if (found == 2)
            state->note(QStringLiteral("face %1 had slipped: detector box side %2, center %3,%4 in the crop (expected %5 at %6)")
                            .arg(index).arg((seen.width() + seen.height()) / 2.0).arg(dlib::center(seen).x())
                            .arg(dlib::center(seen).y()).arg(cropBox).arg(cropSize / 2));
        if (found == 0)
            state->note(QStringLiteral("face %1 not seen by the detector (%2 check), unseen for %3 frames; eyes at %4,%5 size %6 tilt %7")
                            .arg(index).arg(scheduled ? "regular" : "after refusal").arg(track.unseen + (scheduled ? checkEvery : 1))
                            .arg(pose.center.x(), 0, 'f', 0).arg(pose.center.y(), 0, 'f', 0).arg(pose.size, 0, 'f', 1)
                            .arg(pose.roll * 180 / M_PI, 0, 'f', 0));
        // Frames since the face was last confirmed. A check stands for the
        // frames up to the next one; a refused frame for itself.
        if (found > 0)
            track.unseen = 0;
        else if (found == 0)
            track.unseen += scheduled ? checkEvery : 1;
        if (track.unseen >= dropAfter) {
            ++state->dropped;
            state->note(QStringLiteral("face %1 dropped").arg(index));
            tracks.erase(tracks.begin() + index);
            continue;
        }
        ++index;
    }

    // Search the whole frame while no face is followed, and now and then for another one.
    const bool search = tracks.empty() ? number % checkEvery == 0 : int(tracks.size()) < maxFaces && number % searchEvery == 0;
    if (search) {
        std::vector<dlib::rectangle> boxes = state->searchBoxes(gray, searchWidth);
        std::stable_sort(
            boxes.begin(), boxes.end(), [](const auto &a, const auto &b) { return a.area() > b.area(); });
        for (const auto &found : boxes) {
            if (int(tracks.size()) >= maxFaces)
                break;
            const QPointF center((found.left() + found.right()) / 2.0, (found.top() + found.bottom()) / 2.0);
            const double side = (found.width() + found.height()) / 2.0;
            bool known = false;
            for (const auto &track : tracks) {
                const QPointF apart = facePose(track.smoother.points()).center - center;
                known = known || std::hypot(apart.x(), apart.y()) < side * 0.6;
            }
            if (known)
                continue;
            State::Track track;
            const Landmarks points = landmarks(state->predictor(image, found));
            track.smoother.start(points);
            // Faces differ little in this ratio; outside the range the head was turned or tipped when found.
            track.nose = std::clamp(noseRatio(points), 1.25, 1.65);
            // The same pose measure as while following, or the first followed frame would not fit.
            track.fit = fitBox(facePose(points, track.nose), center, side);
            if (track.fit.ratio > 0) {
                tracks.push_back(track);
                ++state->found;
                state->note(QStringLiteral("face %1 found: box center %2,%3 side %4, eye distance %5")
                                .arg(tracks.size() - 1).arg(center.x(), 0, 'f', 0).arg(center.y(), 0, 'f', 0).arg(side, 0, 'f', 0)
                                .arg(facePose(points).size, 0, 'f', 1));
            }
        }
    }

    for (const auto &track : tracks)
        faces.append(withForehead(track.smoother.points()));
#else
    Q_UNUSED(frame);
#endif
    return faces;
}

QString FaceTracker::summary() const
{
#ifdef SNAPCAM_DLIB
    if (state)
        return QStringLiteral("faces found %1 times, dropped %2, corrected %3, frames refused %4")
            .arg(state->found)
            .arg(state->dropped)
            .arg(state->corrections)
            .arg(state->refused);
#endif
    return {};
}

QStringList FaceTracker::takeEvents()
{
    QStringList events;
#ifdef SNAPCAM_DLIB
    if (state)
        events.swap(state->events);
#endif
    return events;
}

void FaceTracker::useLandmarkHelper(const QString &program, const QStringList &arguments)
{
#ifdef SNAPCAM_DLIB
    if (state) {
        state->meshInUse = false;
        state->meshTracks.clear();
        state->helper.start(program, arguments);
    }
#else
    Q_UNUSED(program);
    Q_UNUSED(arguments);
#endif
}

bool FaceTracker::landmarkHelperReady(int waitMs)
{
#ifdef SNAPCAM_DLIB
    if (state && state->finder.started())
        state->finder.ready(waitMs);
    return state && (state->meshInUse || (state->helper.started() && state->helper.ready(waitMs)));
#else
    Q_UNUSED(waitMs);
    return false;
#endif
}

QList<QList<QPointF>> FaceTracker::meshPoints() const
{
    QList<QList<QPointF>> faces;
#ifdef SNAPCAM_DLIB
    if (state)
        for (const auto &track : state->meshTracks)
            if (track.lostFor == 0)
                faces.append(QList<QPointF>(track.mesh.begin(), track.mesh.end()));
#endif
    return faces;
}

QList<QList<float>> FaceTracker::meshExtras() const
{
    QList<QList<float>> faces;
#ifdef SNAPCAM_DLIB
    if (state)
        for (const auto &track : state->meshTracks)
            if (track.lostFor == 0)
                faces.append(QList<float>(track.extra.begin(), track.extra.end()));
#endif
    return faces;
}

bool FaceTracker::useOwnLandmarkMap(const QByteArray &file, QString &error)
{
#ifdef SNAPCAM_DLIB
    if (!state)
        state = std::make_unique<State>();
    if (file.isEmpty()) {
        state->ownMap = {};
        return true;
    }
    return readOwnLandmarkMap(file, state->ownMap, error);
#else
    Q_UNUSED(file);
    error = QStringLiteral("Face tracking is not built in.");
    return false;
#endif
}

bool FaceTracker::useClientLandmarks(const QByteArray &file, QString &error)
{
#ifdef SNAPCAM_DLIB
    if (!state)
        state = std::make_unique<State>();
    if (file.isEmpty()) {
        state->client = {};
        return true;
    }
    return readClientLandmarks(file, state->client, error);
#else
    Q_UNUSED(file);
    error = QStringLiteral("Face tracking is not built in.");
    return false;
#endif
}

void FaceTracker::useFaceDetector(const QString &program, const QStringList &arguments)
{
#ifdef SNAPCAM_DLIB
    if (state)
        state->finder.start(program, arguments);
#else
    Q_UNUSED(program);
    Q_UNUSED(arguments);
#endif
}
