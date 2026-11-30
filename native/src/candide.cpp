#include "candide.h"

#include <QFile>

// Axes of the model: x toward the image's right when the face looks at the
// camera, y up, z toward the camera. Units are arbitrary: the face is about
// 1.1 wide and 2 high.

QByteArray decodeCandide(const QByteArray &data)
{
    static const QByteArray key = QByteArray::fromHex("e9d8f65dc7d4dbe78b52ab5ec9e89859ab5b77b681a503859cc0e64d242254aa");
    QByteArray out(data.size(), Qt::Uninitialized);
    for (qsizetype i = 0; i < data.size(); ++i)
        out[i] = char(data[i] ^ key[i % key.size()]);
    return out;
}

QList<QVector3D> CandideModel::shaped(const QList<double> &shapeWeights, const QList<double> &animationWeights) const
{
    QList<QVector3D> out = vertices;
    const auto apply = [&](const QList<CandideUnit> &units, const QList<double> &weights) {
        for (qsizetype i = 0; i < units.size() && i < weights.size(); ++i)
            for (const auto &move : units[i].moves)
                out[move.vertex] += move.offset * float(weights[i]);
    };
    apply(shape, shapeWeights);
    apply(animation, animationWeights);
    return out;
}

bool parseCandide(const QByteArray &text, CandideModel &model, QString &error)
{
    model = {};
    // Lines of numbers, each with the last comment line before it (unit names are comments).
    struct Line {
        QList<QByteArray> tokens;
        QString comment;
    };
    QList<Line> lines;
    QString comment;
    for (const QByteArray &raw : text.split('\n')) {
        const QByteArray line = raw.trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith('#')) {
            comment = QString::fromLatin1(line.mid(1)).trimmed();
            continue;
        }
        lines.append({line.simplified().split(' '), comment});
    }
    qsizetype at = 0;
    const auto fail = [&](const char *what) {
        error = QStringLiteral("Candide model: %1.").arg(what);
        model = {};
        return false;
    };
    const auto count = [&](int limit) {
        bool ok = false;
        const int value = at < lines.size() && lines[at].tokens.size() == 1 ? lines[at].tokens[0].toInt(&ok) : -1;
        ++at;
        return ok && value >= 0 && value <= limit ? value : -1;
    };
    const auto numbers = [&](int wanted, QList<double> &out) {
        out.clear();
        if (at >= lines.size() || (wanted > 0 && lines[at].tokens.size() != wanted))
            return false;
        for (const QByteArray &token : lines[at].tokens) {
            bool ok = false;
            out.append(token.toDouble(&ok));
            if (!ok)
                return false;
        }
        ++at;
        return true;
    };
    QList<double> row;
    const int vertexCount = count(4096);
    if (vertexCount < 3)
        return fail("no vertex list");
    for (int i = 0; i < vertexCount; ++i) {
        if (!numbers(3, row))
            return fail("a vertex needs three numbers");
        model.vertices.append(QVector3D(row[0], row[1], row[2]));
    }
    const int faceCount = count(16384);
    if (faceCount < 1)
        return fail("no face list");
    for (int i = 0; i < faceCount; ++i) {
        if (!numbers(3, row))
            return fail("a face needs three vertex numbers");
        std::array<int, 3> face{int(row[0]), int(row[1]), int(row[2])};
        for (int index : face)
            if (index < 0 || index >= vertexCount)
                return fail("a face names a vertex the model does not have");
        model.faces.append(face);
    }
    const auto units = [&](QList<CandideUnit> &out, bool withRange) {
        const int unitCount = count(256);
        if (unitCount < 0)
            return false;
        for (int i = 0; i < unitCount; ++i) {
            CandideUnit unit;
            unit.name = at < lines.size() ? lines[at].comment : QString();
            const int moveCount = count(vertexCount);
            if (moveCount < 0)
                return false;
            for (int j = 0; j < moveCount; ++j) {
                if (!numbers(4, row) || row[0] < 0 || row[0] >= vertexCount)
                    return false;
                unit.moves.append({int(row[0]), QVector3D(row[1], row[2], row[3])});
            }
            if (withRange) {
                if (!numbers(2, row) || row[0] > row[1])
                    return false;
                unit.low = row[0];
                unit.high = row[1];
            }
            out.append(unit);
        }
        return true;
    };
    if (!units(model.animation, true))
        return fail("bad animation units");
    if (!units(model.shape, false))
        return fail("bad shape units");
    if (count(0) != 0)
        return fail("deformation units are not supported");
    const int boundCount = count(vertexCount);
    if (boundCount < 0 || (boundCount > 0 && !numbers(boundCount, row)))
        return fail("bad bound vertex list");
    for (double value : std::as_const(row)) {
        if (boundCount > 0 && (value < 0 || value >= vertexCount))
            return fail("a bound vertex the model does not have");
        if (boundCount > 0)
            model.bound.append(int(value));
    }
    // The count before the face planes is the number of face indices in all of them.
    int left = count(faceCount * 8);
    if (left < 0)
        return fail("bad face plane list");
    while (left > 0) {
        if (!numbers(0, row) || row.isEmpty() || row.size() > left)
            return fail("the face planes do not match their count");
        QList<int> plane;
        for (double value : std::as_const(row)) {
            if (value < 0 || value >= faceCount)
                return fail("a face plane names a face the model does not have");
            plane.append(int(value));
        }
        model.planes.append(plane);
        left -= int(row.size());
    }
    return true;
}

bool loadCandide(const QString &path, CandideModel &model, QString &error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) {
        error = QStringLiteral("Could not read the Candide model %1.").arg(path);
        return false;
    }
    // The original client's copy is scrambled; a plain Candide file (the public model) is taken as it is.
    const QByteArray raw = file.readAll();
    const QByteArray text = raw.startsWith("# Candide") ? raw : decodeCandide(raw);
    if (!text.startsWith("# Candide")) {
        error = QStringLiteral("%1 does not decode to a Candide model.").arg(path);
        return false;
    }
    return parseCandide(text, model, error);
}

const QList<CandideLandmark> &candideLandmarks()
{
    static const QList<CandideLandmark> pairs{
        {26, 35}, {59, 31}, {5, 30},  {6, 33},  {94, 28}, {111, 34}, {112, 32}, {53, 36}, {98, 37}, {104, 38},
        {56, 39}, {110, 40}, {100, 41}, {23, 42}, {103, 43}, {97, 44}, {20, 45},  {99, 46}, {109, 47}, {48, 17},
        {49, 19}, {50, 21}, {17, 22}, {16, 24}, {15, 26}, {64, 48},  {7, 51},   {31, 54}, {8, 57},  {79, 53},
        {80, 49}, {85, 55}, {86, 59}, {89, 60}, {87, 62}, {88, 64},  {40, 66},  {65, 7},  {10, 8},  {32, 9},
        {62, 0},  {61, 2},  {63, 4},  {29, 16}, {28, 14}, {30, 12}};
    return pairs;
}
