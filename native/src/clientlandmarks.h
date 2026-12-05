#pragma once

#include "dnnmodel.h"

#include <QImage>
#include <QPointF>
#include <array>
#include <complex>
#include <optional>

// The original's own landmark stage, run from its file (TrackingData/FaceRegressor.bin): a
// network that reads a 132x132 grey square cut about the face and answers 104 points, the first
// 68 the landmarks every face effect hangs on. Read from the client; see "The original's
// landmarks" in native/lens-engine.md.
struct ClientLandmarks {
    bool valid = false;
    dnn::Model model;
    std::array<QPointF, 68> mean; // the shape a face's own frame is laid over, about one unit wide
};

// A face's points in its own frame: picture = (a x - b y + tx, b x + a y + ty).
struct ClientShape {
    double a = 1, b = 0, tx = 0, ty = 0;
    std::array<QPointF, 68> local;
};

namespace clientlandmarks {
inline QPointF toPicture(const ClientShape &shape, QPointF p)
{
    return {shape.a * p.x() - shape.b * p.y() + shape.tx, shape.b * p.x() + shape.a * p.y() + shape.ty};
}

// The least-squares similarity that lays `from` over `to`.
inline void similarity(const std::array<QPointF, 68> &from, const std::array<QPointF, 68> &to, double &a, double &b, double &tx, double &ty)
{
    QPointF meanFrom, meanTo;
    for (int i = 0; i < 68; ++i) {
        meanFrom += from[size_t(i)] / 68;
        meanTo += to[size_t(i)] / 68;
    }
    double dot = 0, cross = 0, spread = 0;
    for (int i = 0; i < 68; ++i) {
        const QPointF s = from[size_t(i)] - meanFrom, d = to[size_t(i)] - meanTo;
        dot += s.x() * d.x() + s.y() * d.y();
        cross += s.x() * d.y() - s.y() * d.x();
        spread += s.x() * s.x() + s.y() * s.y();
    }
    a = spread > 0 ? dot / spread : 1;
    b = spread > 0 ? cross / spread : 0;
    tx = meanTo.x() - (a * meanFrom.x() - b * meanFrom.y());
    ty = meanTo.y() - (b * meanFrom.x() + a * meanFrom.y());
}
} // namespace clientlandmarks

// The shape of 68 points in the picture: the mean shape laid over them, and the points in that frame.
inline ClientShape clientShape(const ClientLandmarks &landmarks, const std::array<QPointF, 68> &points)
{
    ClientShape shape;
    clientlandmarks::similarity(landmarks.mean, points, shape.a, shape.b, shape.tx, shape.ty);
    const double size = shape.a * shape.a + shape.b * shape.b;
    for (int i = 0; i < 68; ++i) {
        const QPointF q = points[size_t(i)] - QPointF(shape.tx, shape.ty);
        shape.local[size_t(i)] = size > 0 ? QPointF((shape.a * q.x() + shape.b * q.y()) / size, (-shape.b * q.x() + shape.a * q.y()) / size) : QPointF();
    }
    return shape;
}

// False with `error` set when the file is not the one this reads.
inline bool readClientLandmarks(const QByteArray &file, ClientLandmarks &landmarks, QString &error)
{
    landmarks = {};
    // The network: a string that starts "obfs", its length in front of it.
    const qsizetype at = file.indexOf("obfs");
    qsizetype length = 0;
    for (int bytes = 5; bytes >= 1 && length == 0; --bytes) {
        if (at - bytes < 0)
            continue;
        quint64 value = 0;
        bool whole = true;
        for (int i = 0; i < bytes; ++i) {
            const quint8 byte = quint8(file[at - bytes + i]);
            value |= quint64(byte & 0x7f) << (7 * i);
            whole = whole && ((byte & 0x80) != 0) == (i + 1 < bytes);
        }
        if (whole && value > 1000 && value <= quint64(file.size() - at))
            length = qsizetype(value);
    }
    if (at < 0 || length == 0 || !dnn::readModel(file.mid(at, length), landmarks.model, error)) {
        if (error.isEmpty())
            error = QStringLiteral("Landmark network: not found in the file.");
        return false;
    }
    if (landmarks.model.channels != 1 || landmarks.model.height != 132 || landmarks.model.width != 132) {
        error = QStringLiteral("Landmark network: not the one this reads.");
        return false;
    }
    // After it, the mean shape: a count of 68, then 68 pairs within a unit of the middle.
    for (qsizetype i = at + length; i + 4 + 68 * 8 <= file.size(); ++i) {
        if (qFromLittleEndian<quint32>(file.constData() + i) != 68)
            continue;
        bool plausible = true;
        double spread = 0;
        for (int k = 0; k < 136 && plausible; ++k) {
            const float value = qFromLittleEndian<float>(file.constData() + i + 4 + k * 4);
            plausible = std::isfinite(value) && std::abs(value) < 1;
            spread += std::abs(value);
        }
        if (!plausible || spread < 10)
            continue;
        for (int k = 0; k < 68; ++k)
            landmarks.mean[size_t(k)] = QPointF(qFromLittleEndian<float>(file.constData() + i + 4 + k * 8),
                                                qFromLittleEndian<float>(file.constData() + i + 8 + k * 8));
        landmarks.valid = true;
        return true;
    }
    error = QStringLiteral("Landmark network: the mean shape was not found.");
    return false;
}

// The client's grey of a picture: (37 R + 74 G + 17 B) / 128.
inline QImage clientGray(const QImage &picture)
{
    const QImage rgb = picture.convertToFormat(QImage::Format_RGB888);
    QImage gray(rgb.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < rgb.height(); ++y) {
        const uchar *from = rgb.constScanLine(y);
        uchar *to = gray.scanLine(y);
        for (int x = 0; x < rgb.width(); ++x, from += 3)
            to[x] = uchar((37 * from[0] + 74 * from[1] + 17 * from[2]) >> 7);
    }
    return gray;
}

// One look: the square about `shape` is cut from `gray` (clientGray), the network run, and its
// points put back in the picture. `points` are the 68 landmarks, `confidence` how sure the
// network is (the client drops a face under 0.961). False when the network could not be run.
inline bool clientLandmarkStep(const ClientLandmarks &landmarks, const QImage &gray, const ClientShape &shape, std::array<QPointF, 68> &points,
                               double &confidence, QString &error)
{
    if (!landmarks.valid || gray.format() != QImage::Format_Grayscale8 || gray.isNull())
        return false;
    // The square: 1.3 times the box of the shape's own points, the picture's pixel 0 on its edge and pixel 131 on the other.
    double left = 1e30, top = 1e30, right = -1e30, bottom = -1e30;
    for (const QPointF &p : shape.local) {
        left = std::min(left, p.x()), right = std::max(right, p.x());
        top = std::min(top, p.y()), bottom = std::max(bottom, p.y());
    }
    const double side = 1.3 * std::max(right - left, bottom - top), x0 = (left + right) / 2 - side / 2, y0 = (top + bottom) / 2 - side / 2;
    const int size = 132;
    const double step = side / (size - 1);
    const double ax = shape.a * step, bx = shape.b * step;
    const QPointF origin = clientlandmarks::toPicture(shape, QPointF(x0, y0));
    dnn::Tensor input, output;
    input.shape(1, size, size);
    for (int j = 0; j < size; ++j)
        for (int i = 0; i < size; ++i) {
            const double x = ax * i - bx * j + origin.x(), y = bx * i + ax * j + origin.y();
            const int xi = std::clamp(int(std::trunc(x + 0.5)), 0, gray.width() - 1), yi = std::clamp(int(std::trunc(y + 0.5)), 0, gray.height() - 1);
            input.values[size_t(j) * size + i] = gray.constScanLine(yi)[xi] / 255.0f;
        }
    if (!dnn::run(landmarks.model, input, output, error))
        return false;
    if (output.channels < 68 * 3 || output.height < 1 || output.width < 1) {
        error = QStringLiteral("Landmark network: its answer is not the shape this reads.");
        return false;
    }
    // For each point a score, and a place within the cell, for every cell: the cells vote by their scores.
    const double cell = double(size) / output.height;
    const int points3 = output.channels / 3;
    std::vector<double> sure(size_t(points3), 0.0);
    for (int p = 0; p < points3; ++p) {
        const float *score = output.plane(p * 3), *dx = output.plane(p * 3 + 1), *dy = output.plane(p * 3 + 2);
        const int cells = output.height * output.width;
        float best = score[0];
        for (int c = 1; c < cells; ++c)
            best = std::max(best, score[c]);
        double sum = 0, x = 0, y = 0;
        for (int c = 0; c < cells; ++c) {
            const double weight = std::exp(double(score[c] - best));
            sum += weight;
            x += weight * (c % output.width + dx[c]);
            y += weight * (c / output.width + dy[c]);
        }
        sure[size_t(p)] = 1 / (1 + std::exp(-double(best)));
        if (p < 68) {
            const double px = x / sum * cell, py = y / sum * cell;
            points[size_t(p)] = QPointF(ax * px - bx * py + origin.x(), bx * px + ax * py + origin.y());
        }
    }
    // How sure: the mean of the surer half of the points.
    std::sort(sure.begin(), sure.end(), std::greater<double>());
    const int half = int(points3 * 0.5 + 0.5);
    confidence = 0;
    for (int i = 0; i < half; ++i)
        confidence += sure[size_t(i)] / half;
    return true;
}

// The seven points toward the hairline, as the client extends the 68: each a sum of twelve
// landmarks with complex weights (so it follows the face's turn and size in the picture).
inline std::array<QPointF, 7> clientForehead(const std::array<QPointF, 68> &points)
{
    static const int base[12] = {0, 3, 13, 16, 27, 28, 30, 33, 36, 39, 42, 45};
    static const float weights[7][12][2] = {
    {{0.42919999f, 0.18099999f}, {0.0184f, 0.1033f}, {0.1054f, -0.073899999f}, {-0.083899997f, -0.1749f}, {0.1534f, -0.1096f}, {-0.1093f, -0.044199999f}, {-0.19760001f, 0.081500001f}, {-0.1868f, 0.063199997f}, {0.53600001f, -0.022500001f}, {0.2498f, 0.0579f}, {0.1066f, -0.059999999f}, {-0.021299999f, -0.0019f}},
    {{0.38150001f, 0.26980001f}, {-0.107f, 0.051800001f}, {0.057799999f, -0.021500001f}, {-0.0405f, -0.27520001f}, {0.32170001f, -0.1171f}, {-0.1212f, -0.073100001f}, {-0.1859f, 0.086400002f}, {-0.2588f, 0.1025f}, {0.54390001f, -0.034699999f}, {0.27180001f, 0.039700001f}, {0.1303f, -0.0484f}, {0.0062000002f, 0.0199f}},
    {{0.3037f, 0.33919999f}, {-0.1726f, -0.0063999998f}, {-0.0162f, 0.0296f}, {0.035599999f, -0.3619f}, {0.45899999f, -0.096299998f}, {-0.1038f, -0.085500002f}, {-0.1948f, 0.067000002f}, {-0.30140001f, 0.1053f}, {0.486f, -0.0272f}, {0.26890001f, 0.0298f}, {0.1442f, -0.029899999f}, {0.091300003f, 0.0363f}},
    {{0.1539f, 0.38710001f}, {-0.1363f, -0.069899999f}, {-0.1393f, 0.058600001f}, {0.18089999f, -0.42570001f}, {0.54170001f, -0.0195f}, {-0.063100003f, -0.058499999f}, {-0.2132f, -0.0139f}, {-0.32179999f, 0.065099999f}, {0.28940001f, -0.0109f}, {0.2306f, 0.039700001f}, {0.17030001f, -0.0187f}, {0.30680001f, 0.066500001f}},
    {{0.0034f, 0.34450001f}, {0.00030000001f, -0.0557f}, {-0.17219999f, 0.0103f}, {0.32699999f, -0.3944f}, {0.45660001f, 0.082099997f}, {-0.061099999f, -0.037999999f}, {-0.18960001f, -0.090800002f}, {-0.32980001f, 0.0054000001f}, {0.0823f, -0.0044999998f}, {0.1804f, 0.079899997f}, {0.2008f, -0.039500002f}, {0.50199997f, 0.1007f}},
    {{-0.074600004f, 0.27169999f}, {0.089199997f, -0.0070000002f}, {-0.1038f, -0.044f}, {0.40009999f, -0.33140001f}, {0.32659999f, 0.1364f}, {-0.080600001f, -0.059700001f}, {-0.1505f, -0.0973f}, {-0.3222f, -0.0274f}, {0.0020000001f, -0.0024000001f}, {0.14820001f, 0.1074f}, {0.2129f, -0.065300003f}, {0.5528f, 0.1189f}},
    {{-0.1191f, 0.1864f}, {0.148f, 0.0471f}, {0.027000001f, -0.094400004f}, {0.44190001f, -0.24869999f}, {0.17730001f, 0.161f}, {-0.097199999f, -0.1002f}, {-0.123f, -0.070600003f}, {-0.2836f, -0.0319f}, {-0.0174f, 0.0098999999f}, {0.1077f, 0.1134f}, {0.2042f, -0.093599997f}, {0.53420001f, 0.1214f}},
    };
    std::array<QPointF, 7> forehead;
    for (int k = 0; k < 7; ++k) {
        std::complex<double> sum;
        for (int j = 0; j < 12; ++j)
            sum += std::complex<double>(weights[k][j][0], weights[k][j][1]) * std::complex<double>(points[size_t(base[j])].x(), points[size_t(base[j])].y());
        forehead[size_t(k)] = QPointF(sum.real(), sum.imag());
    }
    return forehead;
}
