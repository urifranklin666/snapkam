#pragma once

#include "lensframe.h"

#include <QImage>
#include <array>

class QImageReader;

class ColorLut
{
public:
    bool load(const QString &path);
    bool loadArchive(const QString &path, QString &error, LensSettings *effects = nullptr);
    bool loadArchivedTexture(QByteArray png);
    bool loadMask(const QString &path, QSize frameSize);
    bool available() const { return !texture.isNull(); }
    void apply(QImage &rgba, float intensity) const;

private:
    struct Coordinate {
        int lower;
        int upper;
        float fraction;
    };

    bool loadTexture(QImageReader &reader);
    bool setTexture(const QImage &image);

    QImage texture;
    QImage mask;
    std::array<Coordinate, 256> axis;
};
