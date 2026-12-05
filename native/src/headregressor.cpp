#include "headregressor.h"

#include "candide.h"

#include <QtEndian>
#include <cmath>
#include <complex>
#include <cstring>

namespace {
// A tensor of the client's graph file: its numbers, when it carries any.
struct Tensor {
    quint32 type = 0;
    std::vector<quint64> dims;
    std::vector<float> values;
};

// Reads the tensors that follow `at`. They are stored in clear: a type, the dimensions, a flag
// for whether numbers follow, the numbers.
bool readTensors(const QByteArray &data, qsizetype at, int count, std::vector<Tensor> &tensors)
{
    const auto varint = [&](quint64 &value) {
        value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (at >= data.size())
                return false;
            const quint8 byte = quint8(data[at++]);
            value |= quint64(byte & 0x7f) << shift;
            if (byte < 0x80)
                return true;
        }
        return false;
    };
    static const int elementSize[16] = {0, 2, 4, 0, 0, 2, 4, 0, 4, 8, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < count; ++i) {
        Tensor tensor;
        quint64 type = 0, rank = 0;
        if (!varint(type) || !varint(rank) || rank > 8)
            return false;
        tensor.type = quint32(type);
        quint64 total = 1;
        for (quint64 d = 0; d < rank; ++d) {
            quint64 size = 0;
            if (!varint(size))
                return false;
            tensor.dims.push_back(size);
            total = size > (1u << 24) ? 0 : total * size;
        }
        if (tensor.type != 0) {
            if (at >= data.size())
                return false;
            if (data[at++]) {
                const quint64 bytes = total * quint64(elementSize[tensor.type & 0xf]) * ((tensor.type >> 4) & 0xf);
                if (bytes > quint64(data.size() - at))
                    return false;
                if (tensor.type == 0x18) {
                    tensor.values.resize(size_t(total));
                    for (quint64 k = 0; k < total; ++k)
                        tensor.values[size_t(k)] = qFromLittleEndian<float>(data.constData() + at + qsizetype(k) * 4);
                }
                at += qsizetype(bytes);
            }
        }
        tensors.push_back(std::move(tensor));
    }
    return true;
}

QVector3D turned(const double r[3][3], const QVector3D &p)
{
    return QVector3D(float(r[0][0] * p.x() + r[0][1] * p.y() + r[0][2] * p.z()), float(r[1][0] * p.x() + r[1][1] * p.y() + r[1][2] * p.z()),
                     float(r[2][0] * p.x() + r[2][1] * p.y() + r[2][2] * p.z()));
}
} // namespace

bool readHeadRegressor(const QByteArray &perspective, const QByteArray &orthographic, HeadRegressor &regressor, QString &error)
{
    regressor = {};
    // The graph's first tensor: floats, [24][68][3], with its numbers.
    static const char first[] = {0x18, 0x03, 0x18, 0x44, 0x03, 0x01};
    const qsizetype at = perspective.indexOf(QByteArray(first, sizeof first));
    std::vector<Tensor> tensors;
    if (at < 0 || !readTensors(perspective, at, 164, tensors)) {
        error = QStringLiteral("Head regressor: the graph's tensors were not found.");
        return false;
    }
    const auto take = [&](int index, size_t size, std::vector<float> &into) {
        into = tensors[size_t(index)].values;
        return into.size() == size;
    };
    std::vector<float> offset;
    if (!take(0, 24 * 68 * 3, regressor.basis68) || !take(1, 68 * 3, regressor.mean68) || !take(5, 139 * 62, regressor.w1) ||
        !take(6, 62, regressor.b1) || !take(7, 62 * 28, regressor.w2) || !take(9, 28, regressor.b2) || !take(125, 68, regressor.weights) ||
        !take(162, 24 * 115 * 3, regressor.basis115) || !take(163, 115 * 3, regressor.mean115) || !take(116, 1, offset)) {
        error = QStringLiteral("Head regressor: the graph is not the one this reads.");
        return false;
    }
    regressor.depthOffset = offset[0];
    // The mean shape of the orthographic regressor: a count of 68, then 68 pairs within half a unit of the middle.
    for (qsizetype i = 0x22; i + 4 + 68 * 8 <= orthographic.size(); ++i) {
        if (qFromLittleEndian<quint32>(orthographic.constData() + i) != 68)
            continue;
        bool plausible = true;
        double spread = 0;
        for (int k = 0; k < 136 && plausible; ++k) {
            const float value = qFromLittleEndian<float>(orthographic.constData() + i + 4 + k * 4);
            plausible = std::isfinite(value) && std::abs(value) < 1;
            spread += std::abs(value);
        }
        if (!plausible || spread < 10)
            continue;
        for (int k = 0; k < 68; ++k)
            regressor.frameShape[size_t(k)] = QPointF(qFromLittleEndian<float>(orthographic.constData() + i + 4 + k * 8),
                                                      qFromLittleEndian<float>(orthographic.constData() + i + 8 + k * 8));
        regressor.valid = true;
        return true;
    }
    error = QStringLiteral("Head regressor: the mean shape was not found.");
    return false;
}

bool readOwnHeadFit(const QByteArray &data, const CandideModel &candide, HeadRegressor &regressor, QString &error)
{
    regressor = {};
    const auto fail = [&](const char *what) {
        error = QStringLiteral("Own head fit: %1.").arg(QLatin1String(what));
        regressor = {};
        return false;
    };
    if (data.size() < 16 || !data.startsWith("SKHF") || qFromLittleEndian<quint32>(data.constData() + 4) != 1)
        return fail("not a file this reads");
    const quint32 hidden = qFromLittleEndian<quint32>(data.constData() + 8);
    if (hidden == 0 || hidden > 4096)
        return fail("its size is not believable");
    const qsizetype floats = 1 + 68 * 2 + 68 + 139 * qsizetype(hidden) + hidden + qsizetype(hidden) * 28 + 28;
    if (data.size() != 12 + floats * 4 + 68 * (3 * 2 + 3 * 4))
        return fail("its length does not match its size");
    if (candide.vertices.size() != 115 || candide.animation.size() != 14 || candide.shape.size() != 11)
        return fail("the Candide model is not the one it was made for");
    qsizetype at = 12;
    const auto number = [&] {
        const float value = qFromLittleEndian<float>(data.constData() + at);
        at += 4;
        return value;
    };
    regressor.hidden = int(hidden);
    regressor.depthOffset = number();
    for (int i = 0; i < 68; ++i) {
        const float x = number();
        regressor.frameShape[size_t(i)] = QPointF(x, number());
    }
    // The model in the file's axes (y down, z away from the camera): the Candide model's with
    // y and z turned over. Its 24 moves: 13 animation units (both EyesClosed as one), 11 shape units.
    std::vector<const CandideUnit *> first(24, nullptr), second(24, nullptr);
    for (int k = 0; k < 11; ++k)
        first[size_t(k)] = &candide.animation[k];
    first[11] = &candide.animation[11], second[11] = &candide.animation[12], first[12] = &candide.animation[13];
    for (int k = 0; k < 11; ++k)
        first[size_t(13 + k)] = &candide.shape[k];
    regressor.mean115.assign(115 * 3, 0.f);
    regressor.basis115.assign(24 * 115 * 3, 0.f);
    for (int v = 0; v < 115; ++v) {
        regressor.mean115[size_t(v * 3)] = candide.vertices[v].x();
        regressor.mean115[size_t(v * 3 + 1)] = -candide.vertices[v].y();
        regressor.mean115[size_t(v * 3 + 2)] = -candide.vertices[v].z();
    }
    for (int k = 0; k < 24; ++k)
        for (const CandideUnit *unit : {first[size_t(k)], second[size_t(k)]})
            if (unit)
                for (const CandideUnit::Move &move : unit->moves) {
                    if (move.vertex < 0 || move.vertex >= 115)
                        return fail("the Candide model is not the one it was made for");
                    float *into = &regressor.basis115[size_t((k * 115 + move.vertex) * 3)];
                    into[0] += move.offset.x(), into[1] -= move.offset.y(), into[2] -= move.offset.z();
                }
    // The 68 landmarks: each a blend of three of the model's vertices.
    regressor.mean68.assign(68 * 3, 0.f);
    regressor.basis68.assign(24 * 68 * 3, 0.f);
    for (int i = 0; i < 68; ++i) {
        quint16 vertex[3];
        float weight[3];
        for (quint16 &v : vertex) {
            v = qFromLittleEndian<quint16>(data.constData() + at);
            at += 2;
            if (v >= 115)
                return fail("a landmark is on a vertex the model does not have");
        }
        for (float &w : weight)
            w = number();
        for (int n = 0; n < 3; ++n)
            for (int c = 0; c < 3; ++c) {
                regressor.mean68[size_t(i * 3 + c)] += weight[n] * regressor.mean115[size_t(vertex[n] * 3 + c)];
                for (int k = 0; k < 24; ++k)
                    regressor.basis68[size_t((k * 68 + i) * 3 + c)] += weight[n] * regressor.basis115[size_t((k * 115 + vertex[n]) * 3 + c)];
            }
    }
    const auto take = [&](std::vector<float> &into, size_t count) {
        into.resize(count);
        for (float &value : into) {
            value = number();
            if (!std::isfinite(value))
                return false;
        }
        return true;
    };
    if (!take(regressor.weights, 68) || !take(regressor.w1, 139 * size_t(hidden)) || !take(regressor.b1, hidden) ||
        !take(regressor.w2, size_t(hidden) * 28) || !take(regressor.b2, 28))
        return fail("a number in it is not finite");
    regressor.valid = true;
    return true;
}

RegressedHead regressHead(const HeadRegressor &regressor, const QList<QPointF> &landmarks, QSize frame, double frameScale)
{
    RegressedHead head;
    if (!regressor.valid || landmarks.size() < 68 || frame.isEmpty())
        return head;
    using Complex = std::complex<double>;
    // The camera: 82 degrees across, its middle at the picture's.
    const double focal = 0.5 * frame.width() / std::tan(41.0 * M_PI / 180);
    const Complex centre((frame.width() - 1) / 2.0, (frame.height() - 1) / 2.0);
    // The landmarks' own frame: the similarity that lays the mean shape over them, by least squares.
    Complex meanSeen, meanShape;
    for (int i = 0; i < 68; ++i) {
        meanSeen += Complex(landmarks[i].x(), landmarks[i].y()) / 68.0;
        meanShape += Complex(regressor.frameShape[size_t(i)].x(), regressor.frameShape[size_t(i)].y()) * frameScale / 68.0;
    }
    Complex cross;
    double spread = 0;
    for (int i = 0; i < 68; ++i) {
        const Complex seen = Complex(landmarks[i].x(), landmarks[i].y()) - meanSeen;
        const Complex shape = Complex(regressor.frameShape[size_t(i)].x(), regressor.frameShape[size_t(i)].y()) * frameScale - meanShape;
        cross += seen * std::conj(shape);
        spread += std::norm(shape);
    }
    if (spread <= 0 || std::abs(cross) <= 0)
        return head;
    const Complex scale = cross / spread, shift = meanSeen - scale * meanShape;
    const double localFocal = focal / std::abs(scale);
    const Complex localCentre = (centre - shift) / scale;
    std::array<Complex, 68> local;
    std::array<double, 139> input;
    for (int i = 0; i < 68; ++i) {
        local[size_t(i)] = (Complex(landmarks[i].x(), landmarks[i].y()) - shift) / scale;
        input[size_t(i * 2)] = local[size_t(i)].real();
        input[size_t(i * 2 + 1)] = local[size_t(i)].imag();
    }
    input[136] = 1 / localFocal;
    input[137] = std::atan2(localCentre.real(), localFocal);
    input[138] = std::atan2(localCentre.imag(), localFocal);
    // The network: one hidden layer (62 in the original's), ELU.
    const int wide = regressor.hidden;
    std::vector<double> hidden(size_t(wide), 0.0);
    for (int j = 0; j < wide; ++j) {
        double sum = regressor.b1[size_t(j)];
        for (int i = 0; i < 139; ++i)
            sum += input[size_t(i)] * regressor.w1[size_t(i * wide + j)];
        hidden[size_t(j)] = sum > 0 ? sum : std::exp(sum) - 1;
    }
    std::array<double, 28> out;
    for (int j = 0; j < 28; ++j) {
        double sum = regressor.b2[size_t(j)];
        for (int i = 0; i < wide; ++i)
            sum += hidden[size_t(i)] * regressor.w2[size_t(i * 28 + j)];
        out[size_t(j)] = sum;
    }
    for (int k = 0; k < 24; ++k)
        head.coefficients[size_t(k)] = float(out[size_t(k)]);
    // Its turn, R = Rz Ry Rx, in the files' axes (y down, z away from the camera).
    const double cz = std::cos(out[24]), sz = std::sin(out[24]), cy = std::cos(out[25]), sy = std::sin(out[25]), cx = std::cos(out[26]),
                 sx = std::sin(out[26]);
    const double r[3][3] = {{cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx},
                            {sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx},
                            {-sy, cy * sx, cy * cx}};
    const double depth = localFocal / (out[27] + regressor.depthOffset);
    // Across the picture: weighted least squares over the model's 68 points.
    double sumX = 0, sumY = 0, sumW = 0;
    for (int i = 0; i < 68; ++i) {
        QVector3D point(regressor.mean68[size_t(i * 3)], regressor.mean68[size_t(i * 3 + 1)], regressor.mean68[size_t(i * 3 + 2)]);
        for (int k = 0; k < 24; ++k) {
            const float *move = &regressor.basis68[size_t((k * 68 + i) * 3)];
            point += QVector3D(move[0], move[1], move[2]) * head.coefficients[size_t(k)];
        }
        const QVector3D q = turned(r, point);
        const double w = 1 / (q.z() + depth), weight = regressor.weights[size_t(i)];
        const Complex ray = (local[size_t(i)] - localCentre) / localFocal;
        sumX += weight * w * (ray.real() - q.x() * w);
        sumY += weight * w * (ray.imag() - q.y() * w);
        sumW += weight * w * w;
    }
    if (!(sumW > 0) || !std::isfinite(depth) || depth <= 0)
        return head;
    // Back out of the landmarks' frame: its turn is the head's roll.
    const double roll = std::arg(scale), c = std::cos(roll), s = std::sin(roll);
    const double frameTurn[3][3] = {{c, -s, 0}, {s, c, 0}, {0, 0, 1}};
    double turnedR[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            turnedR[i][j] = frameTurn[i][0] * r[0][j] + frameTurn[i][1] * r[1][j] + frameTurn[i][2] * r[2][j];
    const QVector3D place = turned(frameTurn, QVector3D(float(sumX / sumW), float(sumY / sumW), float(depth)));
    // To the engine's axes: y and z change sign on both sides.
    static const double flip[3] = {1, -1, -1};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            head.rotation[i][j] = flip[i] * turnedR[i][j] * flip[j];
    head.translation = QVector3D(place.x(), -place.y(), -place.z());
    head.focal = focal;
    head.valid = true;
    return head;
}

QList<QVector3D> RegressedHead::vertices(const HeadRegressor &regressor) const
{
    QList<QVector3D> points;
    points.reserve(115);
    for (int i = 0; i < 115; ++i) {
        QVector3D point(regressor.mean115[size_t(i * 3)], regressor.mean115[size_t(i * 3 + 1)], regressor.mean115[size_t(i * 3 + 2)]);
        for (int k = 0; k < 24; ++k) {
            const float *move = &regressor.basis115[size_t((k * 115 + i) * 3)];
            point += QVector3D(move[0], move[1], move[2]) * coefficients[size_t(k)];
        }
        points.append(QVector3D(point.x(), -point.y(), -point.z()));
    }
    return points;
}
