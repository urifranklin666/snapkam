#include "headregressor.h"

#include <QtEndian>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "head regressor test failed: %s\n", what);
        exit(1);
    }
}

void varint(QByteArray &out, quint64 value)
{
    while (value >= 0x80) {
        out.append(char((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out.append(char(value));
}

void tensor(QByteArray &out, const std::vector<quint64> &dims, const std::vector<float> &values)
{
    varint(out, 0x18);
    varint(out, dims.size());
    for (quint64 size : dims)
        varint(out, size);
    out.append(char(1));
    for (float value : values) {
        char bytes[4];
        qToLittleEndian(value, bytes);
        out.append(bytes, 4);
    }
}
} // namespace

int main()
{
    // A made-up face: 68 points on a flat oval, half a unit across at most.
    std::vector<float> shape(68 * 2), model(68 * 3);
    for (int i = 0; i < 68; ++i) {
        const double angle = i * 0.37, reach = 0.2 + 0.25 * ((i * 7) % 11) / 11.0;
        shape[size_t(i * 2)] = float(reach * std::cos(angle));
        shape[size_t(i * 2 + 1)] = float(reach * 0.8 * std::sin(angle));
        model[size_t(i * 3)] = shape[size_t(i * 2)];
        model[size_t(i * 3 + 1)] = shape[size_t(i * 2 + 1)];
        model[size_t(i * 3 + 2)] = 0;
    }
    // A graph file as the client's: something before, then 164 tensors. The network's weights
    // are nothing, so its answer is its last biases: no turn, and 0.19 for the distance.
    QByteArray file("Sxxxxsomething obfuscated");
    std::vector<float> lastBias(28, 0.0f);
    lastBias[5] = 0.5f;
    lastBias[27] = 0.19f;
    std::vector<float> move115(24 * 115 * 3, 0.0f), mean115(115 * 3, 0.0f);
    move115[size_t((5 * 115 + 3) * 3 + 1)] = 2; // unit 5 moves vertex 3 down the file's y
    mean115[3 * 3] = 1;
    for (int index = 0; index < 164; ++index) {
        switch (index) {
        case 0: tensor(file, {24, 68, 3}, std::vector<float>(24 * 68 * 3, 0.0f)); break;
        case 1: tensor(file, {68, 3}, model); break;
        case 5: tensor(file, {139, 62}, std::vector<float>(139 * 62, 0.0f)); break;
        case 6: tensor(file, {62}, std::vector<float>(62, 0.0f)); break;
        case 7: tensor(file, {62, 28}, std::vector<float>(62 * 28, 0.0f)); break;
        case 9: tensor(file, {28}, lastBias); break;
        case 116: tensor(file, {}, {0.81f}); break;
        case 125: tensor(file, {68}, std::vector<float>(68, 0.01f)); break;
        case 162: tensor(file, {24, 115, 3}, move115); break;
        case 163: tensor(file, {115, 3}, mean115); break;
        case 2: // a tensor with no numbers and an open size
            varint(file, 0x28);
            varint(file, 1);
            varint(file, 0xffffffffu);
            file.append(char(0));
            break;
        default:
            varint(file, 0);
            varint(file, 0);
        }
    }
    QByteArray mean(0x22, 'h');
    char bytes[4];
    qToLittleEndian(quint32(68), bytes);
    mean.append(bytes, 4);
    for (float value : shape) {
        qToLittleEndian(value, bytes);
        mean.append(bytes, 4);
    }
    HeadRegressor regressor;
    QString error;
    check(readHeadRegressor(file, mean, regressor, error), "the files are read");
    check(regressor.valid && regressor.depthOffset == 0.81f && regressor.b2[27] == 0.19f && regressor.weights.size() == 68, "the tensors are the right ones");
    check(!readHeadRegressor(file.left(file.size() / 2), mean, regressor, error) && !error.isEmpty(), "a cut file is refused");
    check(readHeadRegressor(file, mean, regressor, error), "and read again");

    // The face six units away, a little right of and above the picture's middle, tilted by `roll`.
    const QSize frame(1280, 720);
    const double focal = 0.5 * 1280 / std::tan(41.0 * M_PI / 180);
    for (double roll : {0.0, 0.3}) {
        QList<QPointF> landmarks;
        for (int i = 0; i < 68; ++i) {
            const double x = model[size_t(i * 3)], y = model[size_t(i * 3 + 1)];
            const double px = std::cos(roll) * x - std::sin(roll) * y + 0.3, py = std::sin(roll) * x + std::cos(roll) * y - 0.2;
            landmarks.append(QPointF(639.5 + focal * px / 6, 359.5 + focal * py / 6));
        }
        const RegressedHead head = regressHead(regressor, landmarks, frame);
        check(head.valid, "a head is fitted");
        check(std::abs(head.translation.x() - 0.3) < 1e-3 && std::abs(head.translation.y() - 0.2) < 1e-3 && std::abs(head.translation.z() + 6) < 1e-3,
              "the head is where it was put: right, up (the picture's y turned over), in front of the camera");
        // A tilt clockwise in the picture is a turn about the camera's z the other way, with y up.
        check(std::abs(head.rotation[0][0] - std::cos(roll)) < 1e-4 && std::abs(head.rotation[0][1] - std::sin(roll)) < 1e-4 &&
                  std::abs(head.rotation[2][2] - 1) < 1e-6,
              "the tilt of the landmarks is the head's roll");
        check(std::abs(head.coefficients[5] - 0.5f) < 1e-6, "the unit weights are the network's");
        const QList<QVector3D> vertices = head.vertices(regressor);
        check(vertices.size() == 115 && vertices[3] == QVector3D(1, -1, 0), "the model's vertices carry the units, y up");
    }
    check(!regressHead(regressor, {}, frame).valid && !regressHead({}, QList<QPointF>(68), frame).valid, "nothing without landmarks or files");
    printf("head regressor tests passed\n");
    return 0;
}
