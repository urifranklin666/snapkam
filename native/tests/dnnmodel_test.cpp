#include "baldhead.h"
#include "dnnmodel.h"

#include <QColor>

// A Lens's model without a Lens: a small network written out field by field, wrapped the way
// a Lens wraps it, read back and run; then the bald-head step on a made-up picture.
static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        qWarning("FAIL %s", what);
    }
}

static QByteArray varint(quint64 value)
{
    QByteArray out;
    do {
        const quint8 byte = value & 0x7f;
        value >>= 7;
        out.append(char(byte | (value ? 0x80 : 0)));
    } while (value);
    return out;
}
static QByteArray number(int field, quint64 value) { return varint(quint64(field) << 3) + varint(value); }
static QByteArray bytes(int field, const QByteArray &value) { return varint(quint64(field) << 3 | 2) + varint(quint64(value.size())) + value; }
static quint16 half(float value)
{
    // Enough for the small whole and half numbers used here.
    if (value == 0)
        return 0;
    const quint16 sign = value < 0 ? 0x8000 : 0;
    float magnitude = std::abs(value);
    int exponent = 0;
    while (magnitude >= 2)
        magnitude /= 2, ++exponent;
    while (magnitude < 1)
        magnitude *= 2, --exponent;
    return quint16(sign | (exponent + 15) << 10 | int(std::lround((magnitude - 1) * 1024)));
}
static QByteArray tensor(const QList<int> &dims, const QList<float> &values)
{
    QByteArray out, data;
    for (int i = 0; i < dims.size(); ++i)
        out += number(i + 1, quint64(dims[i]));
    for (float value : values) {
        const quint16 h = half(value);
        data.append(char(h & 0xff)).append(char(h >> 8));
    }
    return out + bytes(5, data);
}
static QByteArray layer(const QByteArray &operation, const QList<QByteArray> &inputs, const QByteArray &output)
{
    QByteArray out = bytes(1, operation);
    for (const QByteArray &input : inputs)
        out += bytes(2, input);
    return out + bytes(3, output);
}
static QByteArray conv(const QByteArray &id, int outputs, int groups, int stride, int pad, int kernel, const QList<int> &dims,
                       const QList<float> &weights, const QList<float> &bias)
{
    return bytes(1, id) + bytes(2, "conv") + number(3, quint64(outputs)) + number(9, quint64(groups)) + number(10, quint64(stride)) +
           bytes(50, tensor(dims, weights)) + bytes(50, tensor({1, outputs, 1, 1}, bias)) + number(109, quint64(pad)) + number(110, quint64(pad)) +
           number(111, quint64(kernel)) + number(112, quint64(kernel));
}

int main()
{
    // Halves, including the smallest kinds.
    check(dnn::halfToFloat(0x3c00) == 1.0f && dnn::halfToFloat(0xc000) == -2.0f && dnn::halfToFloat(0x3800) == 0.5f, "half floats read");
    check(dnn::halfToFloat(0x0001) > 0 && dnn::halfToFloat(0x0001) < 1e-7f && dnn::halfToFloat(0) == 0, "the smallest half floats read");

    // data (2 planes of 4x4) -> a 3x3 depthwise sum with stride 2 -> relu -> a 1x1 mix to one plane (the gate)
    // -> doubled in size -> times the input (product) -> plus the input (sum).
    QByteArray message = number(2, 1) + number(4, 1) + number(4, 2) + number(4, 4) + number(4, 4) + bytes(7, "data");
    QList<float> ones;
    for (int i = 0; i < 18; ++i)
        ones.append(i < 9 ? 1.0f : -1.0f);
    message += bytes(10, layer(conv("a", 2, 2, 2, 1, 3, {2, 1, 3, 3}, ones, {0.5f, 0.5f}), {"data"}, "a"));
    message += bytes(10, layer(bytes(1, "b") + bytes(2, "relu"), {"a"}, "b"));
    // The gate's bias carries a second value, as the hair model's does.
    message += bytes(10, layer(bytes(1, "c") + bytes(2, "conv") + number(3, 1) + number(9, 1) + number(10, 1) + bytes(50, tensor({1, 2, 1, 1}, {0.5f, 1.0f})) +
                                   bytes(50, tensor({1, 1, 1, 1}, {0.25f, 0.0f})) + number(109, 0) + number(110, 0) + number(111, 1) + number(112, 1),
                               {"b"}, "c"));
    const float two = 2.0f;
    message += bytes(10, layer(bytes(1, "d") + bytes(2, "resize") + varint(79 << 3 | 5) + QByteArray(reinterpret_cast<const char *>(&two), 4) + number(85, 0), {"c"}, "d"));
    message += bytes(10, layer(bytes(1, "e") + bytes(2, "eltwise") + number(72, 0), {"data", "d"}, "e"));
    message += bytes(10, layer(bytes(1, "out") + bytes(2, "eltwise") + number(72, 1), {"e", "data"}, "out"));
    message += bytes(13, bytes(1, "out"));
    // Padded past one 4096-byte block, so the wrapper's second key is used too.
    message += bytes(99, QByteArray(5000, 'x'));

    // The wrapper: its own inverse, key by key.
    QByteArray wrapped = "obfs" + message;
    {
        std::mt19937 keys(0x81113ED5u);
        for (qsizetype start = 4; start < wrapped.size(); start += 4096) {
            const char key = char(keys() & 0xff);
            for (qsizetype i = start; i < std::min<qsizetype>(wrapped.size(), start + 4096); ++i)
                wrapped[i] = char(wrapped[i] ^ key);
        }
    }
    check(wrapped.mid(4) != message && dnn::unwrapped(wrapped) == message && dnn::unwrapped(message) == message, "the wrapper comes off, and a plain file is left alone");

    dnn::Model model;
    QString error;
    check(dnn::readModel(wrapped, model, error) && model.layers.size() == 6 && model.channels == 2 && model.height == 4 && model.width == 4 &&
              model.input == "data" && model.output == "out",
          "the model reads");
    check(model.layers.size() == 6 && model.layers[0].groups == 2 && model.layers[0].stride == 2 && model.layers[2].bias.size() == 1 &&
              model.layers[4].product && !model.layers[5].product && model.layers[3].scale == 2,
          "its layers read: groups, stride, one bias for one output, product and sum");

    dnn::Tensor in, out;
    in.shape(2, 4, 4);
    for (int i = 0; i < 16; ++i) {
        in.plane(0)[i] = 1;
        in.plane(1)[i] = float(i);
    }
    check(dnn::run(model, in, out, error) && out.channels == 2 && out.height == 4 && out.width == 4, "the model runs");
    // Plane 0 of all ones: the 3x3 sum at the top-left corner covers 4 points (+0.5 = 4.5), plane 1's is
    // below zero and cut to 0; the gate is 0.5 * 4.5 + 0.25 = 2.5; times the input and plus the input.
    check(out.values.size() == 32 && std::abs(out.plane(0)[0] - 3.5f) < 1e-4f && std::abs(out.plane(1)[1] - 3.5f) < 1e-4f, "a corner's value is the one worked out by hand");
    // The next output of the stride-2 sum covers 6 points: gate 0.5 * 6.5 + 0.25 = 3.5, at the doubled place (2, 0).
    check(out.values.size() == 32 && std::abs(out.plane(0)[2] - 4.5f) < 1e-4f, "the stride and the doubling put values where they belong");

    dnn::Model broken;
    check(!dnn::readModel(number(4, 1) + bytes(7, "data") + bytes(10, layer(bytes(1, "p") + bytes(2, "softmax"), {"data"}, "p")), broken, error) &&
              error.contains("softmax"),
          "an operation that is not run is named");
    in.shape(3, 4, 4);
    check(!dnn::run(model, in, out, error), "an input of another shape is refused");

    // A second input of a few numbers, made as wide as the picture's features and joined to them:
    // data (1 plane of 2x2) and cond (2 numbers) -> cond doubled in size -> cond's planes, then data's.
    // The convolution's weights carry one value too many, as the files' odd-sized tensors do.
    {
        QByteArray two = number(4, 1) + number(4, 1) + number(4, 2) + number(4, 2) + number(4, 1) + number(4, 2) + number(4, 1) + number(4, 1) +
                         bytes(7, "data") + bytes(7, "cond");
        const float twice = 2.0f;
        two += bytes(10, layer(bytes(1, "w") + bytes(2, "resize") + varint(79 << 3 | 5) + QByteArray(reinterpret_cast<const char *>(&twice), 4), {"cond"}, "w"));
        two += bytes(10, layer(bytes(1, "j") + bytes(2, "concat"), {"w", "data"}, "j"));
        two += bytes(10, layer(conv("o", 1, 1, 1, 0, 1, {1, 3, 1, 1}, {1.0f, 2.0f, 4.0f, 8.0f}, {0.0f}), {"j"}, "o"));
        dnn::Model joined;
        check(dnn::readModel(two, joined, error) && joined.extras.size() == 1 && joined.extras[0].name == "cond" && joined.extras[0].channels == 2 &&
                  joined.extras[0].height == 1 && joined.channels == 1 && joined.height == 2,
              "a model with two inputs reads");
        dnn::Tensor picture, cond, result;
        picture.shape(1, 2, 2);
        picture.values = {1, 2, 3, 4};
        cond.shape(2, 1, 1);
        cond.values = {10, 100};
        check(!dnn::run(joined, picture, result, error) && error.contains("cond"), "a missing second input is named");
        check(dnn::run(joined, picture, result, error, {{"cond", cond}}) && result.values.size() == 4 &&
                  std::abs(result.values[0] - (10 + 200 + 4)) < 1e-3f && std::abs(result.values[3] - (10 + 200 + 16)) < 1e-3f,
              "the second input is widened and joined ahead of the picture's planes");
    }

    // The square around a face: its middle a tenth of the way from the eyes to the mouth, its top toward the top of the head.
    QList<QPointF> face(68, QPointF(0, 0));
    for (int i = 36; i <= 41; ++i)
        face[i] = QPointF(80, 100);
    for (int i = 42; i <= 47; ++i)
        face[i] = QPointF(120, 100);
    face[48] = QPointF(85, 150), face[54] = QPointF(115, 150);
    face[0] = QPointF(60, 110), face[16] = QPointF(140, 110);
    baldhead::Settings settings;
    baldhead::Square square = baldhead::squareFor(face, settings);
    check(std::abs(square.centre.x() - 100) < 1e-6 && std::abs(square.centre.y() - 105) < 1e-6 && std::abs(square.turn) < 1e-9 &&
              std::abs(square.side - 2 * 80 * 1.25) < 1e-6,
          "the square sits on the face: a tenth of the way to the mouth, twice the jaw's width times the scale");
    // A quarter turn of the face turns the square as much.
    for (QPointF &point : face)
        point = QPointF(-point.y(), point.x());
    square = baldhead::squareFor(face, settings);
    check(std::abs(square.turn - M_PI / 2) < 1e-9 && std::abs(square.side - 200) < 1e-6, "and turns with it");
    for (QPointF &point : face)
        point = QPointF(point.y(), -point.x());
    check(baldhead::squareFor({}, settings).side == 0, "no points, no square");

    // The laying over: a model whose four planes are constants. Colour 0.5 at full coverage
    // replaces the camera; nothing at no coverage leaves it; and the bottom of the screen stays.
    const auto constant = [&](float rgb, float coverage) {
        QByteArray m = number(4, 1) + number(4, 3) + number(4, 8) + number(4, 8) + bytes(7, "data");
        m += bytes(10, layer(conv("o", 4, 1, 1, 0, 1, {4, 3, 1, 1}, QList<float>(12, 0.0f), {rgb, rgb, rgb, coverage}), {"data"}, "o"));
        dnn::Model made;
        QString problem;
        check(dnn::readModel(m, made, problem), "a constant model reads");
        return made;
    };
    QImage frame(64, 64, QImage::Format_RGB888);
    frame.fill(QColor(40, 80, 120));
    baldhead::Square whole;
    whole.centre = QPointF(32, 32);
    whole.side = 64;
    // 191.25 is 0.75 as a texture, 0.5 after * 2 - 1; 255 is full coverage.
    QImage made = baldhead::repainted(frame, constant(191.25f, 255), {whole}, settings, error);
    check(!made.isNull() && std::abs(qRed(made.pixel(32, 10)) - 128) <= 1 && std::abs(qBlue(made.pixel(32, 10)) - 128) <= 1, "full coverage replaces the camera");
    check(!made.isNull() && made.pixel(32, 62) == frame.pixel(32, 62), "the bottom of the screen keeps the camera");
    made = baldhead::repainted(frame, constant(127.5f, 127.5f), {whole}, settings, error);
    check(!made.isNull() && std::abs(qRed(made.pixel(32, 10)) - 40) <= 1 && std::abs(qGreen(made.pixel(32, 10)) - 80) <= 1, "no coverage leaves the camera");
    {
        // Without the fade (the "Bald Character" component), the bottom is repainted too.
        baldhead::Settings plain = settings;
        plain.fades = false;
        const QImage all = baldhead::repainted(frame, constant(191.25f, 255), {whole}, plain, error);
        check(!all.isNull() && std::abs(qRed(all.pixel(32, 62)) - 128) <= 1, "a layer that does not fade repaints the bottom too");
    }
    {
        // The live camera's way: the answer made once, then laid over wherever the face is now.
        dnn::Tensor answer;
        const dnn::Model half = constant(191.25f, 255);
        check(baldhead::answered(frame, half, whole, settings, answer, error) && answer.channels == 4, "a square is answered on its own");
        QImage moved = frame;
        baldhead::Square elsewhere;
        elsewhere.centre = QPointF(16, 16);
        elsewhere.side = 16;
        baldhead::laidOver(moved, answer, elsewhere, settings);
        check(std::abs(qRed(moved.pixel(16, 16)) - 128) <= 1 && moved.pixel(40, 16) == frame.pixel(40, 16), "an answer is laid over another square than it was made from");
        QImage same = frame;
        baldhead::laidOver(same, answer, whole, settings);
        check(same == baldhead::repainted(frame, half, {whole}, settings, error), "answering and laying over is the whole step");
    }
    whole.side = 16;
    made = baldhead::repainted(frame, constant(191.25f, 255), {whole}, settings, error);
    check(!made.isNull() && made.pixel(4, 4) == frame.pixel(4, 4) && std::abs(qRed(made.pixel(32, 30)) - 128) <= 1, "outside the square nothing changes");

    // What the client's landmark network adds: a prelu with one whole-float slope, the mean of
    // each plane, a sigmoid, and one number a channel multiplied through that channel.
    {
        const float slope = 0.5f;
        QByteArray gate = number(2, 1) + number(4, 1) + number(4, 2) + number(4, 2) + number(4, 2) + bytes(7, "data");
        gate += bytes(10, layer(bytes(1, "p") + bytes(2, "prelu") + bytes(50, number(1, 1) + bytes(5, QByteArray(reinterpret_cast<const char *>(&slope), 4))), {"data"}, "p"));
        gate += bytes(10, layer(bytes(1, "m") + bytes(2, "pool") + number(11, 3), {"p"}, "m"));
        gate += bytes(10, layer(bytes(1, "s") + bytes(2, "sigmoid"), {"m"}, "s"));
        gate += bytes(10, layer(bytes(1, "out") + bytes(2, "eltwise") + number(72, 0), {"p", "s"}, "out"));
        gate += bytes(13, bytes(1, "out"));
        dnn::Model gated;
        QString gateError;
        check(dnn::readModel(gate, gated, gateError) && gated.layers.size() == 4 && gated.layers[0].kind == dnn::Layer::Prelu && gated.layers[0].slope == 0.5f,
              "prelu, pool and sigmoid are read");
        dnn::Tensor in, out;
        in.shape(2, 2, 2);
        in.values = {2, -2, 4, -4, 0, 0, 0, 0};
        check(dnn::run(gated, in, out, gateError) && out.channels == 2 && out.height == 2, "and run");
        // Plane 0 after the prelu is 2, -1, 4, -2: its mean 0.75, and the gate 1 / (1 + e^-0.75).
        const float open = 1 / (1 + std::exp(-0.75f));
        check(out.values.size() == 8 && std::abs(out.values[0] - 2 * open) < 1e-5f && std::abs(out.values[1] + open) < 1e-5f &&
                  std::abs(out.values[3] + 2 * open) < 1e-5f && out.values[4] == 0,
              "a plane is scaled by its own gate");
    }

    if (failures == 0)
        qInfo("dnn model tests passed");
    return failures ? 1 : 0;
}
