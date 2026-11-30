#include "retouch.h"

#include <QImage>
#include <algorithm>
#include <cmath>

static int flatChannel(int channel)
{
    const double value = channel / 255.0;
    const double curve = std::clamp(-0.391731 * value * value + 1.4554 * value - 0.0637, 0.0, 1.0);
    return std::lround((channel + curve * 255.0) / 2.0);
}

int main()
{
    QImage frame(64, 64, QImage::Format_RGBA8888);
    frame.fill(QColor(100, 100, 100, 180));
    applyRetouch(frame, 1);
    const int flat = flatChannel(100);
    if (frame.pixelColor(0, 0) != QColor(flat, flat, flat, 180))
        qFatal("Flat image did not match the smoothing tone curve");
    frame.fill(QColor(100, 100, 100, 180));

    for (int y = 32; y < 64; ++y)
        for (int x = 32; x < 64; ++x)
            frame.setPixelColor(x, y, QColor(160, 174, 192, 180));
    const QImage original = frame;
    applyRetouch(frame, 0);
    if (frame != original)
        qFatal("Zero retouch intensity changed the frame");
    applyRetouch(frame, 1);
    if (frame == original || frame.pixelColor(63, 63) !=
        QColor(flatChannel(160), flatChannel(174), flatChannel(192), 180))
        qFatal("Retouch did not apply the tone curve to the distant flat region");
    if (frame.pixelColor(31, 35) != frame.pixelColor(35, 31) ||
        frame.pixelColor(35, 35).alpha() != 180)
        qFatal("Retouch must blur symmetrically and preserve alpha");
}
