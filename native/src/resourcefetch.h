#pragma once

#include <QString>

// One line of tools/fetch_snap_resources.py's output, as the window shows it.
// The job's steps share the progress bar: the installer download is its first
// 80%, unpacking the next 5%, and the face model the rest.
struct ResourceUpdate {
    enum Kind { None, Progress, Error, Done };
    Kind kind = None;
    double fraction = -1; // of the whole job, 0 to 1; negative when not known
    QString text;
};

ResourceUpdate readResourceLine(const QString &line);

// True when Lenses have what they need: Snap's resource folder `coreResources`
// (its scenarium shader library at least) and, when the build tracks faces,
// the face model at `faceModel`. Otherwise the window offers the download.
bool lensResourcesReady(const QString &coreResources, const QString &faceModel, bool needsFaceModel);
