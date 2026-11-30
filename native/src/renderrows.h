#pragma once

#include <QtConcurrentMap>
#include <QThread>
#include <algorithm>
#include <array>

// Each slice owns disjoint output rows. All slices finish before the next pass reads the image.
template <class Draw> void renderRows(int height, Draw draw)
{
    if (height < 64) {
        draw(0, height);
        return;
    }
    const int count = std::clamp(QThread::idealThreadCount(), 1, 6);
    std::array<int, 6> slices { 0, 1, 2, 3, 4, 5 };
    QtConcurrent::blockingMap(slices.begin(), slices.begin() + count,
        [&](int index) { draw(index * height / count, (index + 1) * height / count); });
}
