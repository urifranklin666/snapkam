#include "resourcefetch.h"

#include <QDir>
#include <QFile>
#include <QObject>
#include <QStringList>
#include <algorithm>

namespace {
QString megabytes(qint64 bytes)
{
    return QString::number(qRound64(bytes / 1048576.0));
}
}

ResourceUpdate readResourceLine(const QString &line)
{
    const QString text = line.trimmed();
    ResourceUpdate update;
    if (text == "done") {
        update.kind = ResourceUpdate::Done;
        update.fraction = 1;
        update.text = QObject::tr("Lenses are ready.");
        return update;
    }
    if (text.startsWith("error ")) {
        update.kind = ResourceUpdate::Error;
        update.text = text.mid(6);
        return update;
    }
    const QStringList parts = text.split(' ');
    if (parts.size() != 4 || parts[0] != "progress")
        return update;
    bool doneOk = false, totalOk = false;
    const qint64 done = parts[2].toLongLong(&doneOk), total = parts[3].toLongLong(&totalOk);
    if (!doneOk || !totalOk || done < 0 || total < 0)
        return update;
    const double share = total > 0 ? std::min(1.0, double(done) / double(total)) : -1;
    if (parts[1] == "installer") {
        update.fraction = share < 0 ? -1 : 0.8 * share;
        update.text = total > 0 ? QObject::tr("Downloading Snap Camera 1.21.0: %1 of %2 MB").arg(megabytes(done), megabytes(total))
                                : QObject::tr("Downloading Snap Camera 1.21.0: %1 MB").arg(megabytes(done));
    } else if (parts[1] == "extract") {
        update.fraction = 0.8 + 0.05 * std::max(0.0, share);
        update.text = QObject::tr("Unpacking the resource files…");
    } else if (parts[1] == "face-model") {
        update.fraction = share < 0 ? -1 : 0.85 + 0.15 * share;
        update.text = share < 0 ? QObject::tr("Downloading the face model…")
                                : QObject::tr("Downloading the face model… %1%").arg(qRound(share * 100));
    } else if (parts[1] == "face-model-only") {
        // The program has its own resources, so the face model is the whole download.
        update.fraction = share;
        update.text = share < 0 ? QObject::tr("Downloading the face model…")
                                : QObject::tr("Downloading the face model… %1%").arg(qRound(share * 100));
    } else {
        return update;
    }
    update.kind = ResourceUpdate::Progress;
    return update;
}

bool lensResourcesReady(const QString &coreResources, const QString &faceModel, bool needsFaceModel)
{
    return QDir(coreResources).exists("scenarium") && (!needsFaceModel || QFile::exists(faceModel));
}
