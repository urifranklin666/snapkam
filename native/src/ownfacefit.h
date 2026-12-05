#pragma once

#include <QByteArray>
#include <QList>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QVector3D>

#include <array>
#include <vector>

// A face's shape without the original client's face mesh files: an expression
// and identity basis of our own on the 468 points our tracker follows, and the
// fit that lays it over a tracked face.
//
// The basis is made by tools/make_face_basis.py from ICT-FaceKit's morphable
// face model (MIT licence): the 468-point model's own shape as the average,
// 51 expression shapes under the names the original gives its own (so a fit's
// weights can be handed to scripts as they are) and identity shapes, one
// standard deviation each. Centimetres, x to the person's left, y up, z out of
// the face, as the 468-point model has it.
struct OwnFaceBasis {
    int points = 0, expressions = 0, identities = 0;
    QList<QByteArray> expressionNames;
    std::vector<float> mean;       // 3 per point
    std::vector<float> expression; // expressions rows of 3 * points
    std::vector<float> identity;   // identities rows of 3 * points
    bool isEmpty() const { return points == 0; }
    int expressionIndex(const char *name) const { return int(expressionNames.indexOf(QByteArray(name))); }
};
// The file's layout is in tools/make_face_basis.py.
bool readOwnFaceBasis(const QByteArray &data, OwnFaceBasis &basis, QString &error);

// What is kept of a face from frame to frame: who it is (the identity weights
// settle over the first frames and are then held) and where it was.
struct OwnFaceState {
    std::vector<float> identity;
    int frames = 0;
    bool placed = false;
    std::array<double, 9> rotation{};
    std::array<double, 3> translation{};
};

struct OwnFaceFit {
    bool valid = false;
    // Model space to the tracking camera's (x right, y up, looking along -z), centimetres.
    std::array<double, 9> rotation{}; // rows
    std::array<double, 3> translation{};
    std::vector<float> weights;  // expressions, 0 to 1
    std::vector<float> identity; // those used
    // The face's points in camera space: at the depth the fitted basis gives each, and across the
    // picture where the tracker saw it.
    std::vector<QVector3D> vertices;
    std::vector<QVector3D> model; // the same points in the basis's own space
    double residual = 0;             // rms distance in the picture, pixels
    QVector3D toCamera(const QVector3D &model) const
    {
        return {float(rotation[0] * model.x() + rotation[1] * model.y() + rotation[2] * model.z() + translation[0]),
                float(rotation[3] * model.x() + rotation[4] * model.y() + rotation[5] * model.z() + translation[1]),
                float(rotation[6] * model.x() + rotation[7] * model.y() + rotation[8] * model.z() + translation[2])};
    }
};

// `points`: the tracker's 468 points in pixels of a picture `frame` large, seen
// through its middle with focal length `focal` (pixels). `scores` are the
// expression weights something else read from the face (the open blendshape
// model's, in the basis's order), which the fit starts from and stays near;
// empty for none. `state` carries the face from the frame before, or is null
// for a single picture.
OwnFaceFit fitOwnFace(const OwnFaceBasis &basis, const QList<QPointF> &points, QSize frame, double focal,
                      const std::vector<float> &scores, OwnFaceState *state);
