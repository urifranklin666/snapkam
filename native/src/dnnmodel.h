#pragma once

// A Lens's own neural network (a ".dnn" file), read and run on the processor.
//
// The file is a protobuf, in a Lens wrapped as "obfs" + the protobuf with one
// key byte XORed over each 4096-byte block; the key bytes are the low bytes of
// std::mt19937 seeded with 0x81113ED5. The message (no schema is published;
// tools/dnn_inspect.py prints one):
//   model:  4 = input dims (repeated), 7 = input name, 10 = layer (repeated),
//           13 = output {1 name}
//   layer:  1 = operation, 2 = input name (repeated), 3 = output name
//   operation: 1 id, 2 type, 3 outputs, 9 groups, 10 stride, 109/110 padding
//           (rows, columns), 111/112 kernel (rows, columns), 72 eltwise mode
//           (0 product, 1 sum), 79 resize scale, 50 = tensor (repeated:
//           weights, then bias) {1..4 dims, 5 little-endian half floats}
//
// Only what the bald-head models and the client's landmark network use is run:
// conv (plain and depthwise), relu, prelu (one slope), sigmoid, pool (the mean of
// each whole plane), eltwise, nearest resize and concat. Another operation is an error
// that names it. Values are planes of floats, channel after channel.

#include <QByteArray>
#include <QList>
#include <QtEndian>
#include <QHash>
#include <QString>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

namespace dnn {

struct Tensor {
    int channels = 0, height = 0, width = 0;
    std::vector<float> values; // channels * height * width
    float *plane(int channel) { return values.data() + size_t(channel) * height * width; }
    const float *plane(int channel) const { return values.data() + size_t(channel) * height * width; }
    void shape(int c, int h, int w)
    {
        channels = c, height = h, width = w;
        values.assign(size_t(c) * h * w, 0.0f);
    }
};

struct Layer {
    enum Kind { Conv, Relu, Eltwise, Resize, Concat, Prelu, Sigmoid, Pool } kind = Relu;
    float slope = 0;      // Prelu: what a value below zero is multiplied by
    QList<QByteArray> inputs;
    QByteArray output;
    // Conv: weights are outputs x (inputs / groups) x kernelRows x kernelColumns.
    int outputs = 0, groups = 1, stride = 1, padRows = 0, padColumns = 0, kernelRows = 1, kernelColumns = 1;
    std::vector<float> weights, bias;
    bool product = false; // Eltwise: product, otherwise sum
    int scale = 2;        // Resize
};

struct Model {
    QByteArray input, output;
    int channels = 0, height = 0, width = 0; // of the input
    // Inputs after the first (a model can take a few numbers beside its picture), each with its shape.
    struct Extra {
        QByteArray name;
        int channels = 0, height = 0, width = 0;
    };
    QList<Extra> extras;
    // Every value the file names as an output, `output` first.
    QList<QByteArray> outputs;
    // Their sizes as the file states them (channels, rows, columns), where it does.
    QHash<QByteArray, std::array<int, 3>> outputShapes;
    QList<Layer> layers;
    bool isEmpty() const { return layers.isEmpty(); }
};

// The protobuf inside a .dnn: as it is, or with the wrapper taken off.
inline QByteArray unwrapped(const QByteArray &file)
{
    if (!file.startsWith("obfs"))
        return file;
    QByteArray out = file.mid(4);
    std::mt19937 keys(0x81113ED5u);
    for (qsizetype start = 0; start < out.size(); start += 4096) {
        const char key = char(keys() & 0xff);
        const qsizetype end = std::min<qsizetype>(out.size(), start + 4096);
        for (qsizetype i = start; i < end; ++i)
            out[i] = char(out[i] ^ key);
    }
    return out;
}

struct Field {
    quint32 number = 0;
    int wire = 0;
    quint64 number64 = 0; // wire 0
    QByteArrayView bytes; // wire 2, and the raw bytes of wire 1 and 5
};

// The fields of one message, in order. False when the bytes are not a message.
inline bool readFields(QByteArrayView message, QList<Field> &out)
{
    qsizetype at = 0;
    const auto varint = [&](quint64 &value) {
        value = 0;
        for (int shift = 0; shift < 64 && at < message.size(); shift += 7) {
            const quint8 byte = quint8(message[at++]);
            value |= quint64(byte & 0x7f) << shift;
            if (!(byte & 0x80))
                return true;
        }
        return false;
    };
    while (at < message.size()) {
        quint64 tag = 0;
        if (!varint(tag))
            return false;
        Field field;
        field.number = quint32(tag >> 3);
        field.wire = int(tag & 7);
        qsizetype length = 0;
        if (field.wire == 0) {
            if (!varint(field.number64))
                return false;
        } else if (field.wire == 1 || field.wire == 5) {
            length = field.wire == 1 ? 8 : 4;
        } else if (field.wire == 2) {
            quint64 size = 0;
            if (!varint(size) || size > quint64(message.size() - at))
                return false;
            length = qsizetype(size);
        } else {
            return false;
        }
        if (length > message.size() - at)
            return false;
        field.bytes = message.sliced(at, length);
        at += length;
        out.append(field);
    }
    return true;
}

inline float halfToFloat(quint16 half)
{
    const quint32 sign = quint32(half & 0x8000) << 16;
    quint32 exponent = (half >> 10) & 0x1f, fraction = half & 0x3ff;
    quint32 bits;
    if (exponent == 0) {
        if (fraction == 0) {
            bits = sign;
        } else {
            // A subnormal: shift the fraction up until its leading bit is the implied one.
            int shift = 0;
            while (!(fraction & 0x400)) {
                fraction <<= 1;
                ++shift;
            }
            bits = sign | quint32(127 - 15 - shift + 1) << 23 | (fraction & 0x3ff) << 13;
        }
    } else if (exponent == 31) {
        bits = sign | 0x7f800000u | fraction << 13;
    } else {
        bits = sign | (exponent + 127 - 15) << 23 | fraction << 13;
    }
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}

inline bool readModel(const QByteArray &file, Model &model, QString &error)
{
    model = {};
    const QByteArray protobuf = unwrapped(file);
    QList<Field> top;
    if (!readFields(protobuf, top)) {
        error = QStringLiteral("The model file is not a .dnn message.");
        return false;
    }
    QList<int> dims;
    for (const Field &field : std::as_const(top)) {
        if (field.number == 4 && field.wire == 0) {
            dims.append(int(field.number64));
        } else if (field.number == 7 && field.wire == 2) {
            if (model.input.isEmpty())
                model.input = field.bytes.toByteArray();
            else
                model.extras.append({field.bytes.toByteArray(), 0, 0, 0});
        } else if (field.number == 13 && field.wire == 2) {
            QList<Field> described;
            if (readFields(field.bytes, described))
                for (const Field &part : std::as_const(described))
                    if (part.number == 1 && part.wire == 2) {
                        if (model.output.isEmpty())
                            model.output = part.bytes.toByteArray();
                        model.outputs.append(part.bytes.toByteArray());
                    } else if (part.number == 2 && part.wire == 2 && !model.outputs.isEmpty()) {
                        QList<Field> sizes;
                        std::array<int, 3> shape{0, 0, 0};
                        if (readFields(part.bytes, sizes))
                            for (const Field &size : std::as_const(sizes))
                                if (size.wire == 0 && size.number >= 1 && size.number <= 3)
                                    shape[size_t(size.number - 1)] = int(size.number64);
                        model.outputShapes.insert(model.outputs.last(), shape);
                    }
        } else if (field.number == 10 && field.wire == 2) {
            QList<Field> parts, operation;
            if (!readFields(field.bytes, parts)) {
                error = QStringLiteral("Layer %1 of the model cannot be read.").arg(model.layers.size());
                return false;
            }
            Layer layer;
            QByteArray type;
            QList<std::vector<float>> tensors;
            QList<QByteArray> rawTensors; // the same, as the bytes they are stored in
            float scale = 2;
            int mode = 0;
            for (const Field &part : std::as_const(parts)) {
                if (part.number == 2 && part.wire == 2)
                    layer.inputs.append(part.bytes.toByteArray());
                else if (part.number == 3 && part.wire == 2)
                    layer.output = part.bytes.toByteArray();
                else if (part.number == 1 && part.wire == 2 && !readFields(part.bytes, operation)) {
                    error = QStringLiteral("Layer %1 of the model cannot be read.").arg(model.layers.size());
                    return false;
                }
            }
            for (const Field &part : std::as_const(operation)) {
                const int number = int(part.number64);
                if (part.number == 2 && part.wire == 2) {
                    type = part.bytes.toByteArray();
                } else if (part.number == 50 && part.wire == 2) {
                    QList<Field> tensor;
                    std::vector<float> values;
                    if (readFields(part.bytes, tensor))
                        for (const Field &piece : std::as_const(tensor))
                            if (piece.number == 5 && piece.wire == 2) {
                                rawTensors.append(piece.bytes.toByteArray());
                                values.resize(size_t(piece.bytes.size() / 2));
                                for (size_t i = 0; i < values.size(); ++i) {
                                    quint16 half;
                                    std::memcpy(&half, piece.bytes.data() + 2 * i, 2);
                                    values[i] = halfToFloat(qFromLittleEndian(half));
                                }
                            }
                    tensors.append(values);
                } else if (part.wire == 0) {
                    switch (part.number) {
                    case 3: layer.outputs = number; break;
                    case 9: layer.groups = number; break;
                    case 10: layer.stride = number; break;
                    case 109: layer.padRows = number; break;
                    case 110: layer.padColumns = number; break;
                    case 111: layer.kernelRows = number; break;
                    case 112: layer.kernelColumns = number; break;
                    case 72: mode = number; break;
                    default: break;
                    }
                } else if (part.number == 79 && part.wire == 5) {
                    std::memcpy(&scale, part.bytes.data(), 4);
                }
            }
            if (type == "conv") {
                layer.kind = Layer::Conv;
                if (tensors.isEmpty() || layer.outputs < 1 || layer.groups < 1 || layer.stride < 1) {
                    error = QStringLiteral("Layer %1 of the model is a convolution without weights.").arg(model.layers.size());
                    return false;
                }
                layer.weights = tensors[0];
                // A tensor with an odd count of values carries one more, unused (the file keeps them in fours of bytes).
                layer.bias.assign(size_t(layer.outputs), 0.0f);
                if (tensors.size() > 1)
                    for (size_t i = 0; i < layer.bias.size() && i < tensors[1].size(); ++i)
                        layer.bias[i] = tensors[1][i];
            } else if (type == "relu") {
                layer.kind = Layer::Relu;
            } else if (type == "eltwise") {
                layer.kind = Layer::Eltwise;
                layer.product = mode == 0;
            } else if (type == "prelu") {
                // One slope, kept as a whole float (the other tensors are halves).
                layer.kind = Layer::Prelu;
                if (rawTensors.isEmpty() || (rawTensors[0].size() != 4 && rawTensors[0].size() != 2)) {
                    error = QStringLiteral("Layer %1 of the model is a prelu with a slope for each channel, which is not run.").arg(model.layers.size());
                    return false;
                }
                if (rawTensors[0].size() == 4)
                    layer.slope = qFromLittleEndian<float>(rawTensors[0].constData());
                else
                    layer.slope = tensors[0][0];
            } else if (type == "sigmoid") {
                layer.kind = Layer::Sigmoid;
            } else if (type == "pool") {
                layer.kind = Layer::Pool;
            } else if (type == "concat") {
                layer.kind = Layer::Concat;
            } else if (type == "resize") {
                layer.kind = Layer::Resize;
                layer.scale = int(std::lround(scale));
                if (layer.scale < 1 || std::abs(scale - float(layer.scale)) > 1e-3f) {
                    error = QStringLiteral("The model resizes by %1, which is not run.").arg(double(scale));
                    return false;
                }
            } else {
                error = QStringLiteral("The model uses the operation \"%1\", which is not run.").arg(QString::fromLatin1(type));
                return false;
            }
            model.layers.append(layer);
        }
    }
    // Four numbers an input, in the inputs' order: count, channels, rows, columns.
    if (dims.size() == 4 * (1 + model.extras.size())) {
        model.channels = dims[1], model.height = dims[2], model.width = dims[3];
        for (qsizetype i = 0; i < model.extras.size(); ++i)
            model.extras[i].channels = dims[4 * i + 5], model.extras[i].height = dims[4 * i + 6], model.extras[i].width = dims[4 * i + 7];
    }
    if (model.layers.isEmpty() || model.input.isEmpty() || model.channels < 1 || model.height < 1 || model.width < 1) {
        error = QStringLiteral("The model file names no input or has no layers.");
        return false;
    }
    if (model.output.isEmpty())
        model.output = model.layers.last().output;
    if (model.outputs.isEmpty())
        model.outputs.append(model.output);
    return true;
}

// `work(first, last)` over [0, count) on the machine's processors: as many of them as the
// job is worth (`size` counts multiply-adds; a small job is not worth starting a thread for).
template <typename Work> inline void inParallel(int count, double size, Work work)
{
    const int worth = int(std::min(size / 400000.0, 64.0)) + 1;
    const int threads = std::clamp(int(std::thread::hardware_concurrency()), 1, std::min({count, worth, 16}));
    if (threads <= 1) {
        work(0, count);
        return;
    }
    std::vector<std::thread> running;
    for (int t = 1; t < threads; ++t)
        running.emplace_back([=] { work(count * t / threads, count * (t + 1) / threads); });
    work(0, count / threads);
    for (auto &thread : running)
        thread.join();
}

// The arithmetic below is built at -O3 whatever the program is built at: at -O2 this compiler
// leaves the loops unvectorised and a run takes two and a half times as long.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("O3")
#endif

// to[i] += weight * from[i]: nearly all of a network's time. On x86-64 Linux the compiler
// also builds it for AVX2 and the program picks that at start on a processor that has it.
#if defined(__GNUC__) && !defined(__clang__) && defined(__x86_64__) && defined(__linux__)
__attribute__((target_clones("avx2", "default")))
#endif
inline void addScaled(float *to, const float *from, float weight, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        to[i] += weight * from[i];
}

inline bool convolve(const Layer &layer, const Tensor &in, Tensor &out, QString &error)
{
    const int perGroup = in.channels / layer.groups;
    const int outHeight = (in.height + 2 * layer.padRows - layer.kernelRows) / layer.stride + 1;
    const int outWidth = (in.width + 2 * layer.padColumns - layer.kernelColumns) / layer.stride + 1;
    const size_t taps = size_t(layer.kernelRows) * layer.kernelColumns;
    if (in.channels % layer.groups || layer.outputs % layer.groups || outHeight < 1 || outWidth < 1 ||
        layer.weights.size() < size_t(layer.outputs) * perGroup * taps) {
        error = QStringLiteral("A convolution's weights do not fit its input (%1 channels into %2).").arg(in.channels).arg(layer.outputs);
        return false;
    }
    out.shape(layer.outputs, outHeight, outWidth);
    const int outPerGroup = layer.outputs / layer.groups;
    const bool point = taps == 1 && layer.stride == 1 && layer.padRows == 0 && layer.padColumns == 0;
    inParallel(layer.outputs, double(layer.outputs) * perGroup * taps * outHeight * outWidth, [&](int first, int last) {
        for (int o = first; o < last; ++o) {
            float *to = out.plane(o);
            std::fill(to, to + size_t(outHeight) * outWidth, layer.bias[size_t(o)]);
            const int group = o / outPerGroup;
            for (int c = 0; c < perGroup; ++c) {
                const float *from = in.plane(group * perGroup + c);
                const float *weights = layer.weights.data() + (size_t(o) * perGroup + c) * taps;
                if (point) {
                    addScaled(to, from, weights[0], size_t(outHeight) * outWidth);
                    continue;
                }
                for (int ky = 0; ky < layer.kernelRows; ++ky)
                    for (int kx = 0; kx < layer.kernelColumns; ++kx) {
                        const float weight = weights[size_t(ky) * layer.kernelColumns + kx];
                        // The output columns and rows whose tap lies inside the input (outside is zero).
                        const int x0 = std::max(0, (layer.padColumns - kx + layer.stride - 1) / layer.stride);
                        const int x1 = std::min(outWidth, (in.width - 1 + layer.padColumns - kx) / layer.stride + 1);
                        const int y0 = std::max(0, (layer.padRows - ky + layer.stride - 1) / layer.stride);
                        const int y1 = std::min(outHeight, (in.height - 1 + layer.padRows - ky) / layer.stride + 1);
                        for (int y = y0; y < y1; ++y) {
                            const float *row = from + size_t(y * layer.stride + ky - layer.padRows) * in.width + (kx - layer.padColumns);
                            float *target = to + size_t(y) * outWidth;
                            if (layer.stride == 1 && x1 > x0)
                                addScaled(target + x0, row + x0, weight, size_t(x1 - x0));
                            else
                                for (int x = x0; x < x1; ++x)
                                    target[x] += weight * row[x * layer.stride];
                        }
                    }
            }
        }
    });
    return true;
}

// A decoder stage in one pass: a value doubled (or more) in size, a depthwise convolution over
// it, relu, and the 1x1 convolutions that read the result. Done layer by layer the three
// values in between are the largest the network makes (39 MB each at the last stage) and the
// time goes into moving them; here each band of rows is made a channel at a time in a buffer
// that stays in the processor's cache, and only the 1x1 convolutions' outputs are kept.
// `points` are those convolutions, `made` their outputs in the same order.
inline bool decoderStage(const Layer &resize, const Layer &depthwise, const QList<const Layer *> &points, const Tensor &in, QList<Tensor> &made,
                         QString &error)
{
    const int scale = resize.scale, height = in.height * scale, width = in.width * scale, channels = in.channels;
    const int kernel = depthwise.kernelRows, pad = depthwise.padRows;
    if (depthwise.groups != channels || depthwise.outputs != channels || depthwise.stride != 1 || depthwise.kernelColumns != kernel ||
        depthwise.padColumns != pad || 2 * pad != kernel - 1 || depthwise.weights.size() < size_t(channels) * kernel * kernel) {
        error = QStringLiteral("A decoder stage of the model is not the shape that is run in one pass.");
        return false;
    }
    made.clear();
    double size = double(channels) * kernel * kernel * height * width;
    for (const Layer *point : points) {
        if (point->weights.size() < size_t(point->outputs) * channels) {
            error = QStringLiteral("A convolution's weights do not fit its input (%1 channels into %2).").arg(channels).arg(point->outputs);
            return false;
        }
        Tensor out;
        out.shape(point->outputs, height, width);
        for (int o = 0; o < point->outputs; ++o)
            std::fill(out.plane(o), out.plane(o) + size_t(height) * width, point->bias[size_t(o)]);
        made.append(std::move(out));
        size += double(channels) * point->outputs * height * width;
    }
    const int rows = 8, bands = (height + rows - 1) / rows, padded = width + 2 * pad;
    inParallel(bands, size, [&](int first, int last) {
        // The doubled picture's rows under one band, with the border of zeros the convolution reads.
        std::vector<float> wide(size_t(rows + 2 * pad) * size_t(padded));
        std::vector<float> sum = std::vector<float>(size_t(width), 0.0f);
        for (int band = first; band < last; ++band) {
            const int top = band * rows, bottom = std::min(height, top + rows);
            for (int c = 0; c < channels; ++c) {
                const float *from = in.plane(c);
                for (int y = top - pad; y < bottom + pad; ++y) {
                    float *row = wide.data() + size_t(y - top + pad) * padded;
                    if (y < 0 || y >= height) {
                        std::fill(row, row + padded, 0.0f);
                        continue;
                    }
                    const float *source = from + size_t(y / scale) * in.width;
                    float *to = row + pad;
                    for (int x = 0; x < in.width; ++x)
                        for (int k = 0; k < scale; ++k)
                            *to++ = source[x];
                }
                const float *weights = depthwise.weights.data() + size_t(c) * kernel * kernel;
                for (int y = top; y < bottom; ++y) {
                    std::fill(sum.begin(), sum.end(), depthwise.bias[size_t(c)]);
                    for (int ky = 0; ky < kernel; ++ky)
                        for (int kx = 0; kx < kernel; ++kx)
                            addScaled(sum.data(), wide.data() + size_t(y - top + ky) * padded + kx, weights[ky * kernel + kx], size_t(width));
                    for (float &value : sum)
                        value = std::max(value, 0.0f);
                    for (qsizetype p = 0; p < points.size(); ++p) {
                        const Layer &point = *points[p];
                        for (int o = 0; o < point.outputs; ++o)
                            addScaled(made[p].plane(o) + size_t(y) * width, sum.data(), point.weights[size_t(o) * channels + c], size_t(width));
                    }
                }
            }
        }
    });
    return true;
}

// The model's output for `input` (which must have the model's input shape) and, for a model
// with more inputs, `extras` by name, each of its own shape.
// `others`, when given, receives the model's outputs after the first by name.
inline bool run(const Model &model, const Tensor &input, Tensor &output, QString &error, const QHash<QByteArray, Tensor> &extras = {},
                QHash<QByteArray, Tensor> *others = nullptr)
{
    if (input.channels != model.channels || input.height != model.height || input.width != model.width) {
        error = QStringLiteral("The model takes %1x%2x%3.").arg(model.channels).arg(model.height).arg(model.width);
        return false;
    }
    for (const Model::Extra &extra : model.extras) {
        const auto given = extras.constFind(extra.name);
        if (given == extras.constEnd() || given->channels != extra.channels || given->height != extra.height || given->width != extra.width) {
            error = QStringLiteral("The model also takes \"%1\" (%2x%3x%4), which was not given.")
                        .arg(QString::fromLatin1(extra.name)).arg(extra.channels).arg(extra.height).arg(extra.width);
            return false;
        }
    }
    // How often each value is still read, so a plane is dropped after its last use.
    QHash<QByteArray, int> uses;
    for (const Layer &layer : model.layers)
        for (const QByteArray &name : layer.inputs)
            ++uses[name];
    ++uses[model.output];
    for (const QByteArray &name : model.outputs)
        ++uses[name];
    QHash<QByteArray, Tensor> values;
    values.insert(model.input, input);
    for (const Model::Extra &extra : model.extras)
        values.insert(extra.name, extras.value(extra.name));
    const auto dropUsed = [&](const Layer &layer) {
        for (const QByteArray &name : layer.inputs)
            if (--uses[name] <= 0)
                values.remove(name);
    };
    for (qsizetype index = 0; index < model.layers.size(); ++index) {
        const Layer &layer = model.layers[index];
        const qsizetype wanted = layer.kind == Layer::Eltwise ? 2 : 1;
        bool known = !layer.inputs.isEmpty() && (layer.kind == Layer::Concat || layer.inputs.size() == wanted);
        for (const QByteArray &name : layer.inputs)
            known = known && values.contains(name);
        if (!known) {
            error = QStringLiteral("Layer %1 of the model reads a value nothing made.").arg(index);
            return false;
        }
        // A decoder stage (decoderStage above): resize, depthwise convolution, relu, then only 1x1
        // convolutions reading the result, and nothing else reading the values in between.
        if (layer.kind == Layer::Resize && index + 3 < model.layers.size()) {
            const Layer &depthwise = model.layers[index + 1], &relu = model.layers[index + 2];
            QList<const Layer *> points;
            for (qsizetype next = index + 3; next < model.layers.size(); ++next) {
                const Layer &point = model.layers[next];
                if (point.kind != Layer::Conv || point.inputs != QList<QByteArray>{relu.output} || point.kernelRows != 1 || point.kernelColumns != 1 ||
                    point.stride != 1 || point.padRows != 0 || point.padColumns != 0 || point.groups != 1)
                    break;
                points.append(&point);
            }
            const Tensor &small = values[layer.inputs[0]];
            if (!points.isEmpty() && depthwise.kind == Layer::Conv && depthwise.inputs == QList<QByteArray>{layer.output} && uses.value(layer.output) == 1 &&
                relu.kind == Layer::Relu && relu.inputs == QList<QByteArray>{depthwise.output} && uses.value(depthwise.output) == 1 &&
                uses.value(relu.output) == points.size() && depthwise.groups == small.channels && depthwise.outputs == small.channels &&
                depthwise.stride == 1 && depthwise.kernelRows == depthwise.kernelColumns && depthwise.padRows == depthwise.padColumns &&
                2 * depthwise.padRows == depthwise.kernelRows - 1 && relu.output != model.output && !model.outputs.contains(relu.output)) {
                QList<Tensor> made;
                if (!decoderStage(layer, depthwise, points, small, made, error))
                    return false;
                dropUsed(layer);
                for (qsizetype p = 0; p < points.size(); ++p)
                    values.insert(points[p]->output, std::move(made[p]));
                index += 2 + points.size();
                continue;
            }
        }
        // A value read here for the last time is changed in place rather than copied.
        const bool last = uses.value(layer.inputs[0]) == 1;
        Tensor made;
        if (layer.kind == Layer::Conv) {
            if (!convolve(layer, values[layer.inputs[0]], made, error))
                return false;
        } else if (layer.kind == Layer::Relu) {
            if (last)
                made = std::move(values[layer.inputs[0]]);
            else
                made = values[layer.inputs[0]];
            inParallel(made.channels, double(made.values.size()), [&](int first, int end) {
                for (float *value = made.plane(first), *stop = made.plane(first) + size_t(end - first) * made.height * made.width; value < stop; ++value)
                    *value = std::max(*value, 0.0f);
            });
        } else if (layer.kind == Layer::Prelu || layer.kind == Layer::Sigmoid) {
            if (last)
                made = std::move(values[layer.inputs[0]]);
            else
                made = values[layer.inputs[0]];
            if (layer.kind == Layer::Prelu)
                for (float &value : made.values)
                    value = value > 0 ? value : value * layer.slope;
            else
                for (float &value : made.values)
                    value = 1 / (1 + std::exp(-value));
        } else if (layer.kind == Layer::Pool) {
            const Tensor &a = values[layer.inputs[0]];
            made.shape(a.channels, 1, 1);
            const size_t count = size_t(a.height) * a.width;
            for (int c = 0; c < a.channels; ++c) {
                double sum = 0;
                for (const float *value = a.plane(c), *stop = value + count; value < stop; ++value)
                    sum += *value;
                made.values[size_t(c)] = float(sum / double(count));
            }
        } else if (layer.kind == Layer::Resize) {
            const Tensor &a = values[layer.inputs[0]];
            made.shape(a.channels, a.height * layer.scale, a.width * layer.scale);
            inParallel(a.channels, double(made.values.size()), [&](int first, int end) {
                for (int c = first; c < end; ++c) {
                    const float *from = a.plane(c);
                    float *to = made.plane(c);
                    for (int y = 0; y < made.height; ++y) {
                        const float *source = from + size_t(y / layer.scale) * a.width;
                        for (int x = 0; x < a.width; ++x)
                            for (int k = 0; k < layer.scale; ++k)
                                *to++ = source[x];
                    }
                }
            });
        } else if (layer.kind == Layer::Concat) {
            // The inputs' planes one after another.
            const Tensor &head = values[layer.inputs[0]];
            int channels = 0;
            for (const QByteArray &name : layer.inputs) {
                const Tensor &part = values[name];
                if (part.height != head.height || part.width != head.width) {
                    error = QStringLiteral("Layer %1 of the model joins values of different sizes.").arg(index);
                    return false;
                }
                channels += part.channels;
            }
            made.shape(channels, head.height, head.width);
            float *to = made.values.data();
            for (const QByteArray &name : layer.inputs) {
                const Tensor &part = values[name];
                to = std::copy(part.values.begin(), part.values.end(), to);
            }
        } else {
            // Two values of one size, or one of them a single plane applied to every channel of the other,
            // or one number a channel applied to the whole of that channel.
            const Tensor &one = values[layer.inputs[0]], &two = values[layer.inputs[1]];
            const bool firstWide = one.channels > two.channels || (one.channels == two.channels && one.values.size() >= two.values.size());
            const QByteArray wideName = layer.inputs[firstWide ? 0 : 1], otherName = layer.inputs[firstWide ? 1 : 0];
            const Tensor &wideValue = values[wideName], &other = values[otherName];
            const bool perChannel = other.channels == wideValue.channels && other.height == 1 && other.width == 1 &&
                                    (wideValue.height != 1 || wideValue.width != 1);
            if (perChannel) {
                if (uses.value(wideName) == 1 && wideName != otherName)
                    made = std::move(values[wideName]);
                else
                    made = wideValue;
                const size_t count = size_t(made.height) * made.width;
                for (int c = 0; c < made.channels; ++c) {
                    const float with = other.values[size_t(c)];
                    for (float *to = made.plane(c), *stop = to + count; to < stop; ++to)
                        *to = layer.product ? *to * with : *to + with;
                }
                dropUsed(layer);
                values.insert(layer.output, std::move(made));
                continue;
            }
            if (wideValue.height != other.height || wideValue.width != other.width || (other.channels != wideValue.channels && other.channels != 1)) {
                error = QStringLiteral("Layer %1 of the model combines values of different sizes.").arg(index);
                return false;
            }
            if (uses.value(wideName) == 1 && wideName != otherName)
                made = std::move(values[wideName]);
            else
                made = wideValue;
            const size_t count = size_t(made.height) * made.width;
            for (int c = 0; c < made.channels; ++c) {
                float *to = made.plane(c);
                const float *with = other.plane(other.channels == 1 ? 0 : c);
                if (layer.product)
                    for (size_t i = 0; i < count; ++i)
                        to[i] *= with[i];
                else
                    for (size_t i = 0; i < count; ++i)
                        to[i] += with[i];
            }
        }
        dropUsed(layer);
        values.insert(layer.output, std::move(made));
    }
    if (!values.contains(model.output)) {
        error = QStringLiteral("The model never makes its output.");
        return false;
    }
    output = values.take(model.output);
    if (others)
        for (const QByteArray &name : model.outputs)
            if (name != model.output && values.contains(name))
                others->insert(name, values.take(name));
    return true;
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif

} // namespace dnn
