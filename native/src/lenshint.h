#pragma once

#include <QString>

// A caption the Lens's scripts asked the client's window to show ("open your
// mouth", "blow a kiss"): a HintsComponent's showHint/hideHint call. The app
// draws the text over the picture; the Lens itself does not draw hints.
struct LensHint {
    QString action; // "show" or "hide"
    QString id;     // e.g. "lens_hint_open_your_mouth"; empty hides the current one
    double seconds = 0; // how long to show it; 0 until hidden
};
