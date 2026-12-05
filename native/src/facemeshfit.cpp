#include "facemeshfit.h"

#include <QDir>
#include <QFile>

#include <cmath>
#include <cstring>

namespace {

// The client's object files: 'S', a seed, then tags and names XORed with a
// keystream from the seed. Object payloads are plain. Only what is needed to
// step over the names is here; tools/ls_object.py unpacks them.
class ObjectReader
{
public:
    explicit ObjectReader(const QByteArray &bytes) : data(bytes)
    {
        if (data.size() < 5 || data.at(0) != 'S') {
            failed = true;
            return;
        }
        std::memcpy(&state, data.constData() + 1, 4);
        position = 5;
    }
    bool ok() const { return !failed; }
    qsizetype at() const { return position; }
    qsizetype left() const { return data.size() - position; }

    // 'o', the class name, then properties until 'e': the payload follows.
    // No property is expected in the files read here.
    bool openObject()
    {
        if (tag() != 'o' || !skipName() || tag() != 'e')
            failed = true;
        return !failed;
    }
    quint64 varint()
    {
        quint64 value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (position >= data.size()) {
                failed = true;
                return 0;
            }
            const quint8 byte = quint8(data.at(position++));
            value |= quint64(byte & 0x7F) << shift;
            if (byte < 0x80)
                return value;
        }
        failed = true;
        return 0;
    }
    bool skip(qsizetype count)
    {
        if (count < 0 || count > left())
            failed = true;
        else
            position += count;
        return !failed;
    }
    template <typename T> bool read(T *out, qsizetype count)
    {
        if (count < 0 || count > left() / qsizetype(sizeof(T))) {
            failed = true;
            return false;
        }
        std::memcpy(out, data.constData() + position, size_t(count) * sizeof(T));
        position += count * qsizetype(sizeof(T));
        return true;
    }
    bool plainText(QByteArray &text)
    {
        const quint64 length = varint();
        if (failed || length > quint64(left())) {
            failed = true;
            return false;
        }
        text = data.mid(position, qsizetype(length));
        position += qsizetype(length);
        return true;
    }

private:
    quint32 step()
    {
        state ^= state << 5;
        state ^= state >> 17;
        state ^= state << 13;
        return state;
    }
    char tag()
    {
        if (position >= data.size()) {
            failed = true;
            return 0;
        }
        return char(quint8(data.at(position++)) ^ quint8(step()));
    }
    bool skipName()
    {
        const quint64 length = varint();
        step(); // a name takes one step of the keystream, whatever its length
        return !failed && skip(qsizetype(length));
    }

    QByteArray data;
    qsizetype position = 0;
    quint32 state = 0;
    bool failed = false;
};

// A half float, as the client converts it.
float halfFloat(quint16 bits)
{
    const quint32 sign = quint32(bits & 0x8000) << 16, exponent = (bits >> 10) & 0x1F, mantissa = quint32(bits & 0x3FF) << 13;
    const quint32 packed = sign | mantissa | (exponent == 0x1F ? 0xFFu << 23 : exponent ? (exponent + 0x70) << 23 : 0);
    float value;
    std::memcpy(&value, &packed, 4);
    return value;
}

bool readHalves(ObjectReader &reader, std::vector<float> &out, qsizetype count)
{
    std::vector<quint16> raw(static_cast<size_t>(count));
    if (!reader.read(raw.data(), count))
        return false;
    out.resize(raw.size());
    for (size_t i = 0; i < raw.size(); ++i)
        out[i] = halfFloat(raw[i]);
    return true;
}

} // namespace

bool readFaceMeshModel(const QByteArray &data, FaceMeshModel &model, QString &error)
{
    const auto fail = [&](const char *what) {
        error = QStringLiteral("Face mesh model: %1.").arg(QLatin1String(what));
        model = {};
        return false;
    };
    ObjectReader reader(data);
    if (!reader.ok() || !reader.openObject())
        return fail("not a serialized object");
    const quint64 version = reader.varint(), dimensions = reader.varint(), vertices = reader.varint(), expressions = reader.varint(),
                  identities = reader.varint();
    if (!reader.ok() || version != 0 || dimensions != 3 || vertices == 0 || vertices > 20000 || expressions > 500 || identities > 500)
        return fail("unsupported header");
    if (!reader.openObject())
        return fail("no transform");
    const quint64 transformVersion = reader.varint(), kind = reader.varint(), rows = reader.varint(), columns = reader.varint();
    if (!reader.ok() || transformVersion != 1 || kind != 1 || rows != 3 * vertices || columns != expressions + identities)
        return fail("unsupported transform");
    FaceMeshModel out;
    out.vertexCount = int(vertices);
    out.expressions = int(expressions);
    out.identities = int(identities);
    if (!readHalves(reader, out.matrix, qsizetype(rows * columns)) || !readHalves(reader, out.average, qsizetype(rows)))
        return fail("matrix cut short");
    const quint64 names = reader.varint();
    for (quint64 i = 0; i < names && reader.ok(); ++i) {
        QByteArray name;
        reader.plainText(name);
        out.expressionNames.append(name);
    }
    if (!reader.ok() || !reader.openObject() || reader.varint() != 0)
        return fail("no topology");
    const quint64 repeats = reader.varint();
    for (quint64 i = 0; i < repeats && reader.ok(); ++i) {
        const quint64 vertex = reader.varint();
        if (vertex >= vertices)
            return fail("a repeated vertex is out of range");
        out.repeats.push_back(int(vertex));
    }
    const quint64 corners = reader.varint();
    if (!reader.ok() || corners % 3 || corners > 300000)
        return fail("bad triangle list");
    for (quint64 i = 0; i < corners && reader.ok(); ++i) {
        const quint64 corner = reader.varint();
        if (corner >= vertices + repeats || corner > 0xFFFF)
            return fail("a triangle corner is out of range");
        out.corners.push_back(quint16(corner));
    }
    const quint64 coordinates = reader.varint();
    if (!reader.ok() || coordinates != vertices + repeats)
        return fail("texture coordinates do not match the vertices");
    std::vector<float> flat(size_t(coordinates) * 2);
    if (!reader.read(flat.data(), qsizetype(flat.size())))
        return fail("texture coordinates cut short");
    for (size_t i = 0; i < flat.size(); i += 2)
        out.coordinates.push_back(QVector2D(flat[i], flat[i + 1]));
    static const char *const partNames[FaceMeshModel::PartCount] = {"Face",          "LeftEyePatch",   "LeftEyeCorner",
                                                                    "RightEyePatch", "RightEyeCorner", "MouthPatch"};
    if (reader.varint() != FaceMeshModel::PartCount)
        return fail("unexpected parts");
    for (const char *expected : partNames) {
        QByteArray name;
        if (!reader.plainText(name) || name != expected)
            return fail("unexpected part name");
    }
    quint64 previous = 0;
    for (int i = 0; i < FaceMeshModel::PartCount; ++i) {
        const quint64 end = reader.varint();
        if (!reader.ok() || end % 3 || end < previous || end > corners)
            return fail("bad part ends");
        out.partEnds[size_t(i)] = int(end / 3);
        previous = end;
    }
    if (!reader.ok() || reader.left() != 0 || previous != corners)
        return fail("unexpected end");
    model = std::move(out);
    return true;
}

bool readFaceMeshFitter(const QByteArray &data, FaceMeshFitter &fitter, QString &error)
{
    const auto fail = [&](const char *what) {
        error = QStringLiteral("Face mesh fitter: %1.").arg(QLatin1String(what));
        fitter = {};
        return false;
    };
    ObjectReader reader(data);
    quint16 version = 0;
    if (!reader.ok() || !reader.openObject() || !reader.read(&version, 1) || version != 7)
        return fail("not a version 7 network regressor");
    if (!reader.openObject() || reader.varint() != 2 || !reader.skip(8))
        return fail("not a version 2 graph");
    // The graph's values, in order. Those stored with data are the weights and
    // constants; the operations that follow are fixed (see fitFaceMesh) and
    // are checked only through the shapes of these values.
    const quint64 count = reader.varint();
    if (!reader.ok() || count != 141)
        return fail("unexpected graph");
    std::vector<std::vector<float>> values(static_cast<size_t>(count));
    std::vector<std::vector<quint64>> shapes(static_cast<size_t>(count));
    for (size_t i = 0; i < count; ++i) {
        const quint64 type = reader.varint(), rank = reader.varint();
        if (!reader.ok() || rank > 4)
            return fail("bad value");
        quint64 size = 1;
        for (quint64 k = 0; k < rank; ++k) {
            shapes[i].push_back(reader.varint());
            size = shapes[i].back() > 100000 ? 0 : size * shapes[i].back();
        }
        if (type == 0)
            continue;
        quint8 stored = 0;
        if (!reader.read(&stored, 1))
            return fail("values cut short");
        if (!stored)
            continue;
        // Type 0x18: four-byte floats.
        if (type != 0x18 || size == 0 || size > 1000000)
            return fail("unexpected stored value");
        values[i].resize(size_t(size));
        if (!reader.read(values[i].data(), qsizetype(size)))
            return fail("values cut short");
    }
    static const int weightAt[4] = {0, 2, 4, 6}, biasAt[4] = {1, 3, 5, 8};
    FaceMeshFitter out;
    for (int i = 0; i < 4; ++i) {
        const auto &shape = shapes[size_t(weightAt[i])];
        FaceMeshFitter::Layer &layer = out.layers[size_t(i)];
        if (shape.size() != 2 || values[size_t(weightAt[i])].empty() || values[size_t(biasAt[i])].size() != shape[1])
            return fail("unexpected layer");
        layer.inputs = int(shape[0]);
        layer.outputs = int(shape[1]);
        layer.weights = values[size_t(weightAt[i])];
        layer.bias = values[size_t(biasAt[i])];
        if (i > 0 && layer.inputs != out.layers[size_t(i - 1)].outputs)
            return fail("layers do not chain");
    }
    // The constants the fixed arithmetic uses: 1, 1e-12, (1, -1, -1), 10 and the head offset.
    const auto is = [&](size_t index, std::initializer_list<float> expected) {
        return values[index].size() == expected.size() && std::equal(expected.begin(), expected.end(), values[index].begin());
    };
    if (out.layers[0].inputs != 139 || out.layers[3].outputs != 117 || !is(20, {1.0f}) || !is(132, {1.0f, -1.0f, -1.0f}) ||
        !is(136, {10.0f}) || values[138].size() != 3)
        return fail("unexpected constants");
    out.headOffset = QVector3D(values[138][0], values[138][1], values[138][2]);
    fitter = std::move(out);
    return true;
}

bool readEyeballCentres(const QByteArray &data, EyeballCentres &centres, QString &error)
{
    const auto fail = [&](const char *what) {
        error = QStringLiteral("Eyeball fitter: %1.").arg(QLatin1String(what));
        centres = {};
        return false;
    };
    ObjectReader reader(data);
    if (!reader.ok() || !reader.openObject())
        return fail("not a serialized object");
    const quint64 version = reader.varint();
    float radius = 0;
    if (!reader.read(&radius, 1) || !reader.openObject())
        return fail("no transform");
    // A matrix of plain floats, six rows (two middles) by the shape weights it
    // takes, then the six values for an average face.
    const quint64 transformVersion = reader.varint(), kind = reader.varint(), rows = reader.varint(), columns = reader.varint();
    float average[6];
    std::vector<float> matrix(size_t(rows == 6 && columns <= 1000 ? rows * columns : 0));
    if (!reader.ok() || transformVersion != 1 || kind != 0 || rows != 6 || columns > 1000 ||
        !reader.read(matrix.data(), qsizetype(matrix.size())) || !reader.read(average, 6))
        return fail("unsupported transform");
    // Files before version 2 store y and z the other way round in sign; the client turns them over on use.
    const float sign = version < 2 ? -1.0f : 1.0f;
    const QVector3D first(average[0], sign * average[1], sign * average[2]), second(average[3], sign * average[4], sign * average[5]);
    centres.valid = true;
    centres.firstIsLeft = first.x() > 0;
    centres.left = centres.firstIsLeft ? first : second;
    centres.right = centres.firstIsLeft ? second : first;
    centres.radius = radius;
    centres.inputs = int(columns);
    centres.sign = sign;
    centres.matrix = std::move(matrix);
    return true;
}

void EyeballCentres::forFace(const FaceMeshFit &fit, int expressions, QVector3D &leftOut, QVector3D &rightOut) const
{
    leftOut = left;
    rightOut = right;
    // The client hands the transform the face's identity weights (the last
    // part of the fitted weights) and it takes as many as it has columns.
    if (!valid || !fit.valid || inputs <= 0 || fit.weights.size() < size_t(expressions + inputs) || matrix.size() != size_t(6 * inputs))
        return;
    float moved[6];
    for (int row = 0; row < 6; ++row) {
        double sum = 0;
        for (int i = 0; i < inputs; ++i)
            sum += double(matrix[size_t(row * inputs + i)]) * fit.weights[size_t(expressions + i)];
        moved[row] = float(sum);
    }
    const QVector3D a(moved[0], sign * moved[1], sign * moved[2]), b(moved[3], sign * moved[4], sign * moved[5]);
    leftOut += firstIsLeft ? a : b;
    rightOut += firstIsLeft ? b : a;
}

bool loadFaceMesh(const QString &coreResources, FaceMeshModel &model, FaceMeshFitter &fitter, QString &error)
{
    const QDir directory(QDir(coreResources).filePath("TrackingData/Mesh_V3"));
    QFile modelFile(directory.filePath("FaceMeshModel.bin")), fitterFile(directory.filePath("FaceMeshFitter.bin"));
    if (!modelFile.open(QIODevice::ReadOnly) || !fitterFile.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("The face mesh files are not in %1.").arg(directory.path());
        return false;
    }
    if (!readFaceMeshModel(modelFile.readAll(), model, error) || !readFaceMeshFitter(fitterFile.readAll(), fitter, error)) {
        model = {};
        fitter = {};
        return false;
    }
    if (model.expressions != 51 || model.identities != 56) {
        error = QStringLiteral("The face mesh model does not match its fitter.");
        model = {};
        fitter = {};
        return false;
    }
    return true;
}

FaceMeshFit fitFaceMesh(const FaceMeshModel &model, const FaceMeshFitter &fitter, const QList<QPointF> &landmarks, QSize frame,
                        double focal)
{
    FaceMeshFit fit;
    if (model.isEmpty() || model.own || fitter.isEmpty() || landmarks.size() < 68 || frame.isEmpty() || focal <= 0)
        return fit;
    // The network takes the landmarks in a frame of their own: upright, about
    // one face wide per unit, centred on the face. It is told where the
    // camera's axis and focal length are in that frame, so the choice of frame
    // only has to be near what it was trained with. The original's exact
    // normalization is not known; this one was chosen by how well the fitted
    // mesh lands on the landmarks.
    QPointF centre, leftEye, rightEye;
    for (int i = 0; i < 68; ++i)
        centre += landmarks[i] / 68.0;
    for (int i = 36; i < 42; ++i)
        leftEye += landmarks[i] / 6.0;
    for (int i = 42; i < 48; ++i)
        rightEye += landmarks[i] / 6.0;
    const double angle = std::atan2(rightEye.y() - leftEye.y(), rightEye.x() - leftEye.x());
    const double c = std::cos(angle), s = std::sin(angle);
    const auto upright = [&](QPointF point) {
        const QPointF d = point - centre;
        return QPointF(c * d.x() + s * d.y(), -s * d.x() + c * d.y());
    };
    double low = 1e30, high = -1e30;
    for (int i = 0; i < 68; ++i) {
        const double x = upright(landmarks[i]).x();
        low = std::min(low, x);
        high = std::max(high, x);
    }
    const double unit = 0.85 * (high - low);
    if (unit <= 0)
        return fit;
    const QPointF axis = upright(QPointF(frame.width() / 2.0, frame.height() / 2.0)) / unit;
    const double f = focal / unit;

    std::vector<double> x(139);
    for (int i = 0; i < 68; ++i) {
        const QPointF point = upright(landmarks[i]) / unit;
        x[size_t(2 * i)] = point.x();
        x[size_t(2 * i + 1)] = point.y();
    }
    x[136] = 1.0 / f;
    x[137] = std::atan2(axis.x(), f);
    x[138] = std::atan2(axis.y(), f);
    for (int index = 0; index < 4; ++index) {
        const FaceMeshFitter::Layer &layer = fitter.layers[size_t(index)];
        std::vector<double> y(layer.bias.begin(), layer.bias.end());
        for (int i = 0; i < layer.inputs; ++i) {
            const float *row = layer.weights.data() + size_t(i) * size_t(layer.outputs);
            const double value = x[size_t(i)];
            for (int o = 0; o < layer.outputs; ++o)
                y[size_t(o)] += value * row[o];
        }
        if (index < 3)
            for (double &value : y)
                value = value > 0 ? value : std::exp(value) - 1; // ELU
        x = std::move(y);
    }
    // 51 expressions (through a softplus), 56 identity shapes, two axes of the
    // rotation, a depth term, the face's place in the picture, and a scale.
    fit.weights.resize(107);
    for (int i = 0; i < 51; ++i)
        fit.weights[size_t(i)] = float(std::log1p(std::exp(x[size_t(i)])));
    for (int i = 51; i < 107; ++i)
        fit.weights[size_t(i)] = float(x[size_t(i)]);
    const auto unitVector = [](QVector3D v) {
        const float length = std::sqrt(std::max(1e-12f, QVector3D::dotProduct(v, v)));
        return v / length;
    };
    const QVector3D first = unitVector(QVector3D(float(x[107]), float(x[108]), float(x[109])));
    QVector3D second = QVector3D(float(x[110]), float(x[111]), float(x[112]));
    second = unitVector(second - first * QVector3D::dotProduct(first, second));
    const QVector3D third = QVector3D::crossProduct(first, second);
    const float scale = float(std::exp(x[116]));
    const QVector3D rows[3] = {first * scale, second * scale, third * scale};
    const double depth = 10.0 / std::exp(x[113]);
    // A head-space point p is at p.x * rows[0] + p.y * rows[1] + p.z * rows[2] + origin.
    const auto turned = [&](QVector3D p) { return rows[0] * p.x() + rows[1] * p.y() + rows[2] * p.z(); };
    const QVector3D origin = QVector3D(float((x[114] - axis.x()) * depth), float(-(x[115] - axis.y()) * depth), float(-f * depth)) +
                             turned(fitter.headOffset);

    const int columns = model.expressions + model.identities;
    fit.vertices.resize(size_t(model.vertexCount));
    for (int v = 0; v < model.vertexCount; ++v) {
        float p[3];
        for (int k = 0; k < 3; ++k) {
            const float *row = model.matrix.data() + size_t(3 * v + k) * size_t(columns);
            double value = model.average[size_t(3 * v + k)];
            for (int j = 0; j < columns; ++j)
                value += double(row[j]) * fit.weights[size_t(j)];
            p[k] = float(value);
        }
        const QVector3D camera = turned(QVector3D(p[0], p[1], p[2])) + origin;
        // Back from the upright picture: turning the picture by `angle` (y down)
        // turns camera space (y up) the other way about its axis.
        fit.vertices[size_t(v)] = QVector3D(float(c * camera.x() + s * camera.y()), float(-s * camera.x() + c * camera.y()), camera.z());
    }
    // The same as a matrix: head space through the pose, then turned back.
    QMatrix4x4 pose(rows[0].x(), rows[1].x(), rows[2].x(), origin.x(), rows[0].y(), rows[1].y(), rows[2].y(), origin.y(), rows[0].z(),
                    rows[1].z(), rows[2].z(), origin.z(), 0, 0, 0, 1);
    QMatrix4x4 back(float(c), float(s), 0, 0, float(-s), float(c), 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    fit.headToCamera = back * pose;
    fit.valid = true;
    return fit;
}
