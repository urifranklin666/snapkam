// Face mesh model and fitter. With a CoreResources.bundle directory as the
// argument it reads the client's files and fits a known face; without, it
// only checks that damaged input is refused.
#include "facemeshfit.h"

#include <QFile>

#include <cmath>
#include <cstdio>

static int failures = 0;
static void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

// The 68 landmarks of the face in runtime/references-3d/53298900875/before.png (1280 x 720), as the engine found them.
static const int face[68][2] = {
#include "facemeshfit_points.inc"
};

int main(int argc, char **argv)
{
    FaceMeshModel model;
    FaceMeshFitter fitter;
    QString error;
    check(!readFaceMeshModel(QByteArray(), model, error) && model.isEmpty(), "an empty model file is refused");
    check(!readFaceMeshModel(QByteArray("Sabcdefgh"), model, error), "a damaged model file is refused");
    check(!readFaceMeshFitter(QByteArray("Xabcdefgh"), fitter, error) && fitter.isEmpty(), "another kind of file is refused");
    check(!fitFaceMesh(model, fitter, {}, QSize(1280, 720), 736).valid, "nothing is fitted without a model");
    EyeballCentres none;
    check(!readEyeballCentres(QByteArray("S1234567"), none, error) && !none.valid, "a damaged eyeball file is refused");
    if (argc > 1) {
        error.clear();
        check(loadFaceMesh(QString::fromLocal8Bit(argv[1]), model, fitter, error), "the client's files load");
        if (!error.isEmpty())
            fprintf(stderr, "%s\n", qPrintable(error));
        check(model.vertexCount == 1313 && model.textureVertexCount() == 1349 && model.partEnds[FaceMeshModel::MouthPatch] == 2568,
              "the model has its vertices, texture vertices and triangles");
        check(fitter.layers[0].inputs == 139 && fitter.layers[3].outputs == 117, "the network has its layers");
        const auto fitAt = [&](double degrees, double &worst, double &depth) {
            const double a = degrees * M_PI / 180, focal = 368.118 / 360 * 720;
            QList<QPointF> points;
            for (const auto &p : face) {
                const double x = p[0] - 640, y = p[1] - 360;
                points.append(QPointF(640 + std::cos(a) * x - std::sin(a) * y, 360 + std::sin(a) * x + std::cos(a) * y));
            }
            const FaceMeshFit fit = fitFaceMesh(model, fitter, points, QSize(1280, 720), focal);
            if (!fit.valid)
                return false;
            // The eye and mouth patches of the mesh against the landmarks around the eyes and inside the lips.
            const auto centre = [&](int part) {
                QPointF sum;
                int count = 0;
                for (int t = model.partEnds[size_t(part - 1)]; t < model.partEnds[size_t(part)]; ++t)
                    for (int k = 0; k < 3; ++k) {
                        const QVector3D v = fit.vertices[size_t(model.positionOf(model.corners[size_t(3 * t + k)]))];
                        sum += QPointF(640 + focal * v.x() / -v.z(), 360 - focal * v.y() / -v.z());
                        ++count;
                        depth = -v.z();
                    }
                return sum / count;
            };
            const auto mean = [&](int from, int to) {
                QPointF sum;
                for (int i = from; i < to; ++i)
                    sum += points[i] / double(to - from);
                return sum;
            };
            const auto apart = [](QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); };
            // The model's left eye is the person's, on the right of the picture.
            worst = std::max({apart(centre(FaceMeshModel::LeftEyePatch), mean(42, 48)), apart(centre(FaceMeshModel::RightEyePatch), mean(36, 42)),
                              apart(centre(FaceMeshModel::MouthPatch), mean(60, 68))});
            return true;
        };
        double worst = 0, depth = 0, tilted = 0;
        check(fitAt(0, worst, depth) && worst < 14, "the fitted mesh's eyes and mouth land on the landmarks");
        check(depth > 20 && depth < 35, "the face is fitted at a believable distance");
        check(fitAt(40, tilted, depth) && std::abs(tilted - worst) < 0.5, "a face tilted in the picture is fitted as well");
        printf("face mesh fit: worst of eyes and mouth %.1f px, depth %.1f cm\n", worst, depth);
        // The matrix form of the pose places a vertex where the fit did.
        {
            QList<QPointF> points;
            for (const auto &p : face)
                points.append(QPointF(p[0], p[1]));
            const FaceMeshFit fit = fitFaceMesh(model, fitter, points, QSize(1280, 720), 368.118 / 360 * 720);
            const int columns = model.expressions + model.identities;
            QVector3D head;
            for (int k = 0; k < 3; ++k) {
                double value = model.average[size_t(k)];
                for (int j = 0; j < columns; ++j)
                    value += double(model.matrix[size_t(k) * size_t(columns) + size_t(j)]) * fit.weights[size_t(j)];
                head[k] = float(value);
            }
            check((fit.headToCamera.map(head) - fit.vertices[0]).length() < 1e-3f, "the pose matrix agrees with the fitted vertices");
        }
        // The eyeballs sit behind the eye patches of the average face, one each side.
        QFile eyeballFile(QString::fromLocal8Bit(argv[1]) + "/TrackingData/Mesh_V3/EyeballsFitter.bin");
        EyeballCentres eyeballs;
        check(eyeballFile.open(QIODevice::ReadOnly) && readEyeballCentres(eyeballFile.readAll(), eyeballs, error), "the eyeball file reads");
        QVector3D patch;
        int count = 0;
        for (int t = model.partEnds[FaceMeshModel::Face]; t < model.partEnds[FaceMeshModel::LeftEyePatch]; ++t)
            for (int k = 0; k < 3; ++k, ++count) {
                const int v = model.positionOf(model.corners[size_t(3 * t + k)]);
                patch += QVector3D(model.average[size_t(3 * v)], model.average[size_t(3 * v + 1)], model.average[size_t(3 * v + 2)]);
            }
        patch /= float(count);
        check(eyeballs.valid && eyeballs.left.x() > 0 && eyeballs.right.x() < 0 && std::abs(eyeballs.left.x() - patch.x()) < 1 &&
                  std::abs(eyeballs.left.y() - patch.y()) < 1 && patch.z() - eyeballs.left.z() > 0.5f && patch.z() - eyeballs.left.z() < 2.5f,
              "the left eyeball is behind the left eye patch");
        // With the fitted face's shape the eyeballs stay behind its eye patches, a little closer in x and y than the average's.
        {
            QList<QPointF> points;
            for (const auto &p : face)
                points.append(QPointF(p[0], p[1]));
            const FaceMeshFit fit = fitFaceMesh(model, fitter, points, QSize(1280, 720), 368.118 / 360 * 720);
            QVector3D left, right;
            eyeballs.forFace(fit, model.expressions, left, right);
            const QMatrix4x4 toHead = fit.headToCamera.inverted();
            QVector3D fitted;
            int corners = 0;
            for (int t = model.partEnds[FaceMeshModel::Face]; t < model.partEnds[FaceMeshModel::LeftEyePatch]; ++t)
                for (int k = 0; k < 3; ++k, ++corners)
                    fitted += toHead.map(fit.vertices[size_t(model.positionOf(model.corners[size_t(3 * t + k)]))]);
            fitted /= float(corners);
            check(eyeballs.inputs == 50 && (left - eyeballs.left).length() > 0.01f && (left - eyeballs.left).length() < 1.0f,
                  "the face's shape moves the eyeballs a little");
            check(std::abs(fitted.x() - left.x()) < 0.5f && std::abs(fitted.y() - left.y()) < 0.3f && fitted.z() - left.z() > 0.8f &&
                      fitted.z() - left.z() < 1.8f && right.x() < 0,
                  "the fitted face's left eyeball is behind its left eye patch");
        }
    }
    if (failures)
        return 1;
    printf("face mesh fit tests passed\n");
    return 0;
}
