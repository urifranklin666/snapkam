#pragma once
#include "headmesh.h"

QVector3D shadeWing(const QVector3D &base, const QVector3D &normal, const QVector3D &view,
    const WingMesh &material, const HeadLighting &lighting);
