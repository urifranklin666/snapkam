#pragma once

#include <QByteArray>
#include <QList>
#include <QPointF>
#include <QString>
#include <QVector3D>
#include <array>

// The face model the original client fits to a face: Candide-3, as shipped in
// CoreResources.bundle/Candide/candide3reduce14AU. 115 vertices and 186
// triangles of a generic face, x to the model's left... see candide.cpp for
// the axes. A face is the base vertices plus weighted units: shape units give
// a person's proportions (eye distance, mouth width, ...) and animation units
// their expression (jaw drop, brow raise, ...).
struct CandideUnit {
    QString name;
    struct Move {
        int vertex;
        QVector3D offset;
    };
    QList<Move> moves;
    double low = -1, high = 1; // allowed weights; the file gives them for animation units only
};

struct CandideModel {
    QList<QVector3D> vertices;
    QList<std::array<int, 3>> faces;
    QList<CandideUnit> animation, shape;
    QList<int> bound;          // the model's outline, as the client lists it
    QList<QList<int>> planes;  // groups of triangles, as the client lists them
    bool isEmpty() const { return vertices.isEmpty(); }
    // The vertices with these unit weights applied. Missing weights count as 0.
    QList<QVector3D> shaped(const QList<double> &shapeWeights, const QList<double> &animationWeights) const;
};

// The file is the model's text XORed with a repeating 32-byte key.
QByteArray decodeCandide(const QByteArray &data);
// Parses decoded text. Returns false with `error` set when it is not a model this reads.
bool parseCandide(const QByteArray &text, CandideModel &model, QString &error);
bool loadCandide(const QString &path, CandideModel &model, QString &error);

// Which of the 68 face landmarks sits on which Candide vertex. The other
// vertices have no landmark.
struct CandideLandmark {
    int vertex, landmark;
};
const QList<CandideLandmark> &candideLandmarks();
