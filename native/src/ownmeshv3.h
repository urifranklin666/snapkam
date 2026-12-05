#pragma once

#include "facemeshfit.h"
#include "ownfacefit.h"

#include <QByteArray>
#include <QString>

// Our own face mesh in the original's place: CoreResources.bundle/
// TrackingData/Mesh_V3/OwnFaceMesh.bin. It holds the expression basis of our
// own (ownfacefit.h) on the 468 tracked points, the texture layout and the eye
// and mouth pieces (CoreProject/own/facemesh/), and the eyeball middles. Its
// layout is in CoreProject/own/facemesh/MESH-V3-FORMAT.md and it is written by
// CoreProject/own/facemesh/build_mesh_v3.py.
//
// There is no trained fitter in it: the engine fits the basis to the tracker's
// points itself, with fitOwnFace. `model` is the mesh as drawing takes it
// (topology, texture layout, expression names, eyes) and `basis` is the same
// face's shapes as the fit takes them. `model.matrix` and `model.average` stay
// empty: the shapes are in `basis`.
bool readOwnFaceMesh(const QByteArray &data, FaceMeshModel &model, OwnFaceBasis &basis, EyeballCentres &eyes, QString &error);

// A fitted own mesh as the rest of the engine takes a fitted face: the camera
// space points, the expression weights first and the identity weights after
// them, and the model space to the camera. `model` gives the expression count.
FaceMeshFit ownFaceMeshFit(const FaceMeshModel &model, const OwnFaceFit &fit);
