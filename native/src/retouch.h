#pragma once

#include <QSize>

class QImage;

struct RetouchSettings {
    double intensity = 0;
    QSize blurSize;
};

void applyRetouch(QImage &frame, float intensity, QSize blurSize = {});
