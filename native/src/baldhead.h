#pragma once

// The hair template's own way of hiding the wearer's hair: its model
// (bald_model.dnn, run by dnnmodel.h) repaints a square cut around the face,
// and the "ML Bald" layer lays the result over the camera picture.
//
// The model takes the square as 320x320 RGB, 0 to 255, and gives four planes
// of about 127 to 255. As a texture that is 0.5 to 1, which the layer's
// material reads as `value * 2 - 1`: a colour already multiplied by its
// coverage, and the coverage. Its result is
//     colour + (1 - coverage) * camera
// mixed back to the plain camera toward the bottom of the screen
// (smoothstep from 1 - edgecrop over edgeBlur, measured up from the bottom).
//
// **Where the square lies** is read from the client (runtime/scratch/facecrop-re, its
// FaceCropAlignment of type 2, the only one the captured Lenses use): with A and B the
// middles of the eyes (points 42 to 47 and 36 to 41), E their middle and M the middle of the
// mouth's corners (48 and 54), the square's middle is E + weight * (M - E), its half side
// the jaw's width (point 0 to point 16) times the provider's textureScale, and its turn
// atan2(d.y + U.x, d.x - U.y) for d = A - B and U = E - M: the mean of the eye line's turn
// and that of the line from the mouth to the eyes. Nothing is smoothed or kept in the picture.

#include "dnnmodel.h"

#include <QImage>
#include <QList>
#include <QPointF>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace baldhead {

struct Square {
    QPointF centre;
    double side = 0;
    double turn = 0; // radians, the face's roll: the square's top is toward the top of the head
};

struct Settings {
    double textureScale = 1.25; // the provider's
    double mouthWeight = 0.1;   // the middle: from between the eyes (0) toward the mouth (1)
    double edgecrop = 0.9, edgeBlur = 0.2; // the layer's material
    // The square's side over the client's (twice the jaw's width times textureScale), for measuring.
    double faceSides = 1;
    // The middle's shift toward the top of the head, in eye-to-mouth distances, for measuring.
    double lift = 0.0;
    // False for a layer that shows the square whole (the "Bald Character" component's material
    // has no fade toward the bottom of the screen).
    bool fades = true;
    // The numbers a model with a second input is given beside the picture (that component's
    // model: which of hair, brows, beard and bald it is to remove).
    QList<float> condition;
};

inline QPointF middle(const QList<QPointF> &points, int first, int last)
{
    QPointF sum;
    for (int i = first; i <= last; ++i)
        sum += points[i];
    return sum / double(last - first + 1);
}

// The square for a face given as the 68 points (eyes 36 to 47, mouth 48 to 67).
inline Square squareFor(const QList<QPointF> &points, const Settings &settings)
{
    Square square;
    if (points.size() < 68)
        return square;
    const QPointF left = middle(points, 36, 41), right = middle(points, 42, 47), mouth = (points[48] + points[54]) / 2;
    const QPointF eyes = (left + right) / 2, across = right - left, up = eyes - mouth;
    const double jaw = std::hypot(points[16].x() - points[0].x(), points[16].y() - points[0].y());
    if (!(jaw > 1))
        return square;
    square.turn = std::atan2(across.y() + up.x(), across.x() - up.y());
    square.centre = eyes - up * settings.mouthWeight + up * settings.lift;
    square.side = 2 * jaw * settings.faceSides * settings.textureScale;
    return square;
}

inline float smoothstep(float low, float high, float x)
{
    const float t = std::clamp((x - low) / std::max(high - low, 1e-6f), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// The model's answer for one square of `camera` (RGB888): the four planes it gives. False
// leaves `error` set.
inline bool answered(const QImage &camera, const dnn::Model &model, const Square &square, const Settings &settings, dnn::Tensor &made, QString &error)
{
    if (model.channels != 3) {
        error = QStringLiteral("The bald-head model does not take a colour picture.");
        return false;
    }
    const int width = camera.width(), height = camera.height();
    const double cosine = std::cos(square.turn), sine = std::sin(square.turn);
    const auto pixel = [&](int x, int y) { return camera.constScanLine(std::clamp(y, 0, height - 1)) + 3 * std::clamp(x, 0, width - 1); };
    dnn::Tensor in;
    in.shape(3, model.height, model.width);
    for (int row = 0; row < model.height; ++row)
        for (int column = 0; column < model.width; ++column) {
            // The frame under this point of the square, between its four pixels; past the frame's edge, the edge.
            const double u = (column + 0.5) / model.width - 0.5, v = (row + 0.5) / model.height - 0.5;
            const double atX = square.centre.x() + (u * cosine - v * sine) * square.side - 0.5;
            const double atY = square.centre.y() + (u * sine + v * cosine) * square.side - 0.5;
            const int x = int(std::floor(atX)), y = int(std::floor(atY));
            const float fx = float(atX - x), fy = float(atY - y);
            const uchar *a = pixel(x, y), *b = pixel(x + 1, y), *c = pixel(x, y + 1), *d = pixel(x + 1, y + 1);
            for (int channel = 0; channel < 3; ++channel)
                in.plane(channel)[size_t(row) * model.width + column] =
                    (a[channel] * (1 - fx) + b[channel] * fx) * (1 - fy) + (c[channel] * (1 - fx) + d[channel] * fx) * fy;
        }
    QHash<QByteArray, dnn::Tensor> extras;
    for (const dnn::Model::Extra &extra : model.extras) {
        dnn::Tensor given;
        given.shape(extra.channels, extra.height, extra.width);
        for (size_t i = 0; i < given.values.size() && i < size_t(settings.condition.size()); ++i)
            given.values[i] = settings.condition[qsizetype(i)];
        extras.insert(extra.name, given);
    }
    if (!dnn::run(model, in, made, error, extras))
        return false;
    if (made.channels != 4) {
        error = QStringLiteral("The bald-head model gives %1 planes where colour and coverage are four.").arg(made.channels);
        return false;
    }
    return true;
}

// The model's answer laid over `out` (RGB888) on `square`, as the Lens's layer does. The
// square need not be the one the answer was made from: on a live camera the newest answer
// there is goes on the face where it is now.
inline void laidOver(QImage &out, const dnn::Tensor &made, const Square &square, const Settings &settings)
{
    if (!(square.side > 2) || made.channels != 4 || made.width < 2 || made.height < 2)
        return;
    const int width = out.width(), height = out.height();
    const double cosine = std::cos(square.turn), sine = std::sin(square.turn);
    // The frame's pixels under the square.
    double left = width, right = 0, top = height, bottom = 0;
    for (const QPointF &corner : {QPointF(-0.5, -0.5), QPointF(0.5, -0.5), QPointF(-0.5, 0.5), QPointF(0.5, 0.5)}) {
        const double x = square.centre.x() + (corner.x() * cosine - corner.y() * sine) * square.side;
        const double y = square.centre.y() + (corner.x() * sine + corner.y() * cosine) * square.side;
        left = std::min(left, x), right = std::max(right, x);
        top = std::min(top, y), bottom = std::max(bottom, y);
    }
    const int x0 = std::max(0, int(std::floor(left))), x1 = std::min(width, int(std::ceil(right)) + 1);
    const int y0 = std::max(0, int(std::floor(top))), y1 = std::min(height, int(std::ceil(bottom)) + 1);
    if (y1 <= y0 || x1 <= x0)
        return;
    uchar *bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    dnn::inParallel(y1 - y0, double(y1 - y0) * (x1 - x0) * 40, [&](int first, int last) {
        for (int y = y0 + first; y < y0 + last; ++y) {
            uchar *line = bits + y * stride;
            // The hair template's layer fades out toward the bottom of the screen.
            const float shown = !settings.fades ? 1.0f
                                                : smoothstep(float(1 - settings.edgecrop), float(1 - settings.edgecrop + settings.edgeBlur), 1 - (y + 0.5f) / height);
            if (shown <= 0)
                continue;
            for (int x = x0; x < x1; ++x) {
                const double dx = x + 0.5 - square.centre.x(), dy = y + 0.5 - square.centre.y();
                const double u = (dx * cosine + dy * sine) / square.side + 0.5, v = (-dx * sine + dy * cosine) / square.side + 0.5;
                if (u < 0 || u > 1 || v < 0 || v > 1)
                    continue;
                const double sx = std::clamp(u * made.width - 0.5, 0.0, double(made.width - 1)), sy = std::clamp(v * made.height - 0.5, 0.0, double(made.height - 1));
                const int ix = std::min(int(sx), made.width - 2), iy = std::min(int(sy), made.height - 2);
                const float fx = float(sx - ix), fy = float(sy - iy);
                float value[4];
                for (int channel = 0; channel < 4; ++channel) {
                    const float *plane = made.plane(channel) + size_t(iy) * made.width + ix;
                    const float texel = (plane[0] * (1 - fx) + plane[1] * fx) * (1 - fy) + (plane[made.width] * (1 - fx) + plane[made.width + 1] * fx) * fy;
                    // As an 8-bit texture read by the material: 0 to 1, then * 2 - 1.
                    value[channel] = std::clamp(texel / 255.0f, 0.0f, 1.0f) * 2 - 1;
                }
                for (int channel = 0; channel < 3; ++channel) {
                    const float before = line[3 * x + channel] / 255.0f;
                    const float over = value[channel] + (1 - value[3]) * before;
                    line[3 * x + channel] = uchar(std::lround(std::clamp(before + (over - before) * shown, 0.0f, 1.0f) * 255));
                }
            }
        }
    });
}

// `frame` with every face's square repainted by the model. A failure leaves
// `error` set and returns a null image.
inline QImage repainted(const QImage &frame, const dnn::Model &model, const QList<Square> &squares, const Settings &settings, QString &error)
{
    QImage out = frame.convertToFormat(QImage::Format_RGB888);
    for (const Square &square : squares) {
        if (!(square.side > 2))
            continue;
        dnn::Tensor made;
        // Each face's square is cut from the picture as the faces before it left it.
        if (!answered(out, model, square, settings, made, error))
            return {};
        laidOver(out, made, square, settings);
    }
    return out;
}

} // namespace baldhead
