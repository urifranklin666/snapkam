#pragma once

#include <QByteArray>
#include <QList>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QVector3D>
#include <array>
#include <vector>

// The original's own fit of a head to a face's 68 landmarks, run from its files
// (TrackingData/CandidePespectiveRegressor.bin, and CandideRegressor.bin for the mean shape the
// landmarks are laid over). One pass of a small network gives the head's turn, its distance, and
// the Candide model's 24 unit weights (13 of expression, 11 of the person's proportions); where
// the head is across the picture then follows from the landmarks by least squares. Read from the
// client; see "The original's head fit" in native/lens-engine.md.
struct HeadRegressor {
    bool valid = false;
    std::vector<float> basis68, mean68;   // the model's 68 landmark points: [24][68][3] moves, [68][3] at rest
    std::vector<float> basis115, mean115; // the whole Candide model: [24][115][3], [115][3]
    std::vector<float> w1, b1, w2, b2;    // 139 -> hidden -> 28
    int hidden = 62;
    std::vector<float> weights;           // how much each landmark counts in placing the head
    float depthOffset = 0.81f;
    std::array<QPointF, 68> frameShape;   // the mean shape, about one unit wide
};

// False with `error` set when the files are not the ones this reads.
bool readHeadRegressor(const QByteArray &perspective, const QByteArray &orthographic, HeadRegressor &regressor, QString &error);

struct CandideModel;
// A head fit of our own in the original's place: TrackingData/OwnHeadFit.bin, written by
// tools/make_head_fit.py (the layout is in its heading). The same kind of fit, with a network
// trained here; the model it moves is the open Candide model the bundle carries (`candide`: its
// 14 animation units with the two EyesClosed as one, then its 11 shape units), and the 68
// landmarks are places on that model the file lists.
bool readOwnHeadFit(const QByteArray &data, const CandideModel &candide, HeadRegressor &regressor, QString &error);

// A fitted head. Everything is in the engine's camera space (x right, y up, the camera looking
// down -z) and the Candide model's own axes (y up) and units.
struct RegressedHead {
    bool valid = false;
    double rotation[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; // model to camera
    QVector3D translation;               // where the model's origin is, in model units
    std::array<float, 24> coefficients{}; // 13 action units (both EyesClosed as one), then 11 shape units
    double focal = 0;                    // pixels
    // The model's 115 vertices with the fitted weights, in its own axes and units.
    QList<QVector3D> vertices(const HeadRegressor &regressor) const;
};

// `landmarks` are the 68 points in `frame` pixels. `frameScale` stretches the frame the landmarks
// are handed to the network in (1 as the client has it), for measuring.
RegressedHead regressHead(const HeadRegressor &regressor, const QList<QPointF> &landmarks, QSize frame, double frameScale = 1);
