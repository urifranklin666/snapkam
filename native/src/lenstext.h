#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>

// What a Component.Text stores, as far as it is drawn here.
struct LensTextStyle {
    QString text;
    QByteArray font; // the Lens's own font file (TrueType or OpenType); empty for the system's sans serif
    double size = 48;
    QColor fill{255, 255, 255};
    int horizontalAlignment = 1; // 0 left, 1 centre, 2 right
    int verticalAlignment = 1;   // 0 bottom, 1 centre, 2 top
    int horizontalOverflow = 0;  // 0 overflow, 1 truncate, 2 wrap, 3 shrink
    int verticalOverflow = 0;    // 0 overflow, 1 truncate, 2 shrink
    double letterSpacing = 0;
    bool outline = false;
    double outlineSize = 0; // 0..1, of the largest outline the engine draws
    QColor outlineColor{0, 0, 0};
    bool shadow = false;
    QPointF shadowOffset; // in the same measure as the outline size; y up
    QColor shadowColor{0, 0, 0};
    bool background = false;
    QColor backgroundColor{0, 0, 0};
};

// The text as a picture (premultiplied RGBA), and where it sits.
struct LensTextPicture {
    QImage image;
    QRectF rect; // clip coordinates, y up, like LensImageEffect::rect
};

// How many pixels of a `frame`-sized picture one unit of a text's size is.
double lensTextPixelsPerSize(QSize frame);

// Lays `style` out in `rect` (clip coordinates, y up: the text's ScreenTransform rectangle)
// of a picture `frame` pixels large. An empty image when there is nothing to draw.
LensTextPicture drawLensText(const LensTextStyle &style, const QRectF &rect, QSize frame);

// The text with the engine's templates ({{Time}}, {{Date}}, {{Day}} ...) filled in; names
// the desktop has nothing for ({{DisplayName}}, {{City}}) are left out.
QString lensTextFilled(const QString &text);
