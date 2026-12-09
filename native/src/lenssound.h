#pragma once

#include <QByteArray>
#include <QString>

// A sound a Lens's scripts asked for. The engine collects these from the
// script host and the app plays them on the speakers: `data` is the track's
// bytes for a play (the archive member at `path`), empty for the other actions.
struct LensSound {
    QString component; // UID of the AudioComponent
    QString path;      // the track's archive member
    QString action;    // "play", "stop", "pause", "resume" or "volume"
    float volume = 1;
    bool loop = false;
    QByteArray data;
};
