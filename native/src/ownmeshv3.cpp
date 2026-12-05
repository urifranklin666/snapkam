#include "ownmeshv3.h"

#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// A little-endian reader that stops at the first short read.
class Reader
{
public:
    explicit Reader(const QByteArray &bytes) : data(bytes) {}
    bool ok() const { return !failed; }
    qsizetype left() const { return data.size() - at; }

    quint8 byte()
    {
        if (left() < 1) {
            failed = true;
            return 0;
        }
        return quint8(data.at(at++));
    }
    quint16 half()
    {
        if (left() < 2) {
            failed = true;
            return 0;
        }
        const quint16 value = qFromLittleEndian<quint16>(data.constData() + at);
        at += 2;
        return value;
    }
    quint32 word()
    {
        if (left() < 4) {
            failed = true;
            return 0;
        }
        const quint32 value = qFromLittleEndian<quint32>(data.constData() + at);
        at += 4;
        return value;
    }
    float real()
    {
        if (left() < 4) {
            failed = true;
            return 0;
        }
        const float value = qFromLittleEndian<float>(data.constData() + at);
        at += 4;
        return value;
    }
    QByteArray take(qsizetype count)
    {
        if (count < 0 || left() < count) {
            failed = true;
            return {};
        }
        const QByteArray out = data.mid(at, count);
        at += count;
        return out;
    }
    template <typename T> bool takeInto(std::vector<T> &into, qsizetype count, T (Reader::*read)())
    {
        into.resize(size_t(count));
        for (qsizetype i = 0; i < count; ++i)
            into[size_t(i)] = (this->*read)();
        return !failed;
    }

private:
    const QByteArray &data;
    qsizetype at = 0;
    bool failed = false;
};

bool finite(const std::vector<float> &values)
{
    for (float value : values)
        if (!std::isfinite(value))
            return false;
    return true;
}

} // namespace

bool readOwnFaceMesh(const QByteArray &data, FaceMeshModel &model, OwnFaceBasis &basis, EyeballCentres &eyes, QString &error)
{
    const auto fail = [&](const char *what) {
        error = QStringLiteral("Own face mesh: %1.").arg(QLatin1String(what));
        model = {};
        basis = {};
        eyes = {};
        return false;
    };
    if (data.size() < 36 || std::memcmp(data.constData(), "SCMV0001", 8) != 0)
        return fail("not a version 1 own mesh");
    Reader reader(data);
    reader.take(8);
    const quint32 points = reader.word(), expressions = reader.word(), identities = reader.word();
    const quint32 textureVertices = reader.word(), repeats = reader.word(), corners = reader.word();
    const quint32 parts = reader.word();
    if (!reader.ok() || points == 0 || points > 4096 || expressions == 0 || expressions > 256 || identities > 512 ||
        corners % 3 || corners > 300000 || parts != FaceMeshModel::PartCount || textureVertices != points + repeats)
        return fail("unsupported sizes");

    OwnFaceBasis shapes;
    for (quint32 i = 0; i < expressions; ++i) {
        const int length = reader.byte();
        const QByteArray name = reader.take(length);
        if (!reader.ok() || name.isEmpty())
            return fail("a name is cut short or empty");
        shapes.expressionNames.append(name);
    }
    const qsizetype row = qsizetype(points) * 3;
    if (!reader.takeInto(shapes.mean, row, &Reader::real) ||
        !reader.takeInto(shapes.expression, row * qsizetype(expressions), &Reader::real) ||
        !reader.takeInto(shapes.identity, row * qsizetype(identities), &Reader::real))
        return fail("the shapes are cut short");
    if (!finite(shapes.mean) || !finite(shapes.expression) || !finite(shapes.identity))
        return fail("a shape is not finite");

    FaceMeshModel mesh;
    mesh.own = true;
    mesh.vertexCount = int(points);
    mesh.expressions = int(expressions);
    mesh.identities = int(identities);
    mesh.expressionNames = shapes.expressionNames;
    for (quint32 i = 0; i < repeats; ++i) {
        const quint32 point = reader.word();
        if (!reader.ok() || point >= points)
            return fail("a repeated point is out of range");
        mesh.repeats.push_back(int(point));
    }
    for (quint32 i = 0; i < corners; ++i) {
        const quint16 corner = reader.half();
        if (!reader.ok() || corner >= textureVertices)
            return fail("a triangle corner is out of range");
        mesh.corners.push_back(corner);
    }
    mesh.coordinates.resize(size_t(textureVertices));
    for (quint32 i = 0; i < textureVertices; ++i) {
        const float u = reader.real(), v = reader.real();
        if (!reader.ok() || !std::isfinite(u) || !std::isfinite(v))
            return fail("a texture coordinate is cut short or not finite");
        mesh.coordinates[size_t(i)] = QVector2D(u, v);
    }
    qsizetype previous = 0;
    for (int i = 0; i < FaceMeshModel::PartCount; ++i) {
        const quint32 end = reader.word();
        if (!reader.ok() || end % 3 || qsizetype(end) < previous || end > corners)
            return fail("a part end is out of range");
        mesh.partEnds[size_t(i)] = int(end / 3);
        previous = end;
    }
    if (previous != qsizetype(corners))
        return fail("the parts do not cover the triangles");

    EyeballCentres eyeballs;
    float centres[7];
    for (float &value : centres)
        value = reader.real();
    if (!reader.ok() || !finite(std::vector<float>(centres, centres + 7)) || centres[6] <= 0)
        return fail("the eyeballs are cut short");
    eyeballs.valid = true;
    eyeballs.firstIsLeft = true;
    eyeballs.left = QVector3D(centres[0], centres[1], centres[2]);
    eyeballs.right = QVector3D(centres[3], centres[4], centres[5]);
    eyeballs.radius = centres[6];
    eyeballs.inputs = 0;
    if (reader.left() != 0)
        return fail("unexpected bytes at the end");

    shapes.points = int(points);
    shapes.expressions = int(expressions);
    shapes.identities = int(identities);
    model = std::move(mesh);
    basis = std::move(shapes);
    eyes = eyeballs;
    return true;
}

FaceMeshFit ownFaceMeshFit(const FaceMeshModel &model, const OwnFaceFit &fit)
{
    FaceMeshFit out;
    if (!fit.valid || model.isEmpty())
        return out;
    out.valid = true;
    out.vertices = fit.vertices;
    // The drawing and the eyeballs take the expression weights first, in the
    // model's order, then the identity weights.
    out.weights.assign(size_t(model.expressions), 0.f);
    const int expressions = std::min(model.expressions, int(fit.weights.size()));
    for (int i = 0; i < expressions; ++i)
        out.weights[size_t(i)] = fit.weights[size_t(i)];
    out.weights.insert(out.weights.end(), fit.identity.begin(), fit.identity.end());
    QMatrix4x4 toCamera(float(fit.rotation[0]), float(fit.rotation[1]), float(fit.rotation[2]), float(fit.translation[0]),
                        float(fit.rotation[3]), float(fit.rotation[4]), float(fit.rotation[5]), float(fit.translation[1]),
                        float(fit.rotation[6]), float(fit.rotation[7]), float(fit.rotation[8]), float(fit.translation[2]),
                        0, 0, 0, 1);
    out.headToCamera = toCamera;
    return out;
}
