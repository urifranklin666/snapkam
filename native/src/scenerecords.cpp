#include "scenerecords.h"
#include <QJsonArray>
#include <QtEndian>
#include <cstring>

namespace {
float floatAt(const char *data)
{
    const auto bits = qFromLittleEndian<quint32>(data);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}
}

QJsonObject decodeSceneRecords(QByteArrayView scene, QString &error)
{
    qsizetype pos = 0;
    auto fail = [&](QString reason) -> QJsonObject {
        error = QStringLiteral("%1 at scene byte %2").arg(reason).arg(pos);
        return {};
    };
    // Version 2 starts with a table of strings that records name by index.
    // Version 1 (stock meshes such as the head binding's Occluder.mesh) has no
    // table: every record carries its name, and string values, inline.
    const quint32 version = scene.size() >= 76 ? qFromLittleEndian<quint32>(scene.data()) : 0;
    if (version != 1 && version != 2)
        return fail("Expected a version 1 or 2 scene header");
    const bool inlineNames = version == 1;
    const auto end = qFromLittleEndian<quint32>(scene.data() + 4);
    const auto count = inlineNames ? 0u : qFromLittleEndian<quint32>(scene.data() + 72);
    pos = inlineNames ? 72 : 76;
    if (end < pos || end > scene.size() || count > (end - pos) / 4)
        return fail("Invalid scene header bounds");
    QList<QString> names{QString()};
    for (quint32 i = 0; i < count; ++i) {
        if (end - pos < 4)
            return fail("Truncated string length");
        const auto length = qFromLittleEndian<quint32>(scene.data() + pos);
        pos += 4;
        if (length > end - pos)
            return fail("Truncated string");
        names.append(QString::fromUtf8(scene.sliced(pos, length)));
        pos += length;
    }
    struct Group { QJsonObject header; QJsonArray records; };
    QList<Group> groups{Group{}};
    const qsizetype start = pos;
    qsizetype decodedArrayBytes = 0;
    while (end - pos >= 2) {
        const auto offset = pos;
        const int tag = qFromLittleEndian<quint16>(scene.data() + pos);
        pos += 2;
        if (tag == 0) {
            Group finished = groups.takeLast();
            if (groups.isEmpty()) {
                if (pos != end)
                    return fail("Premature root terminator");
                return {{"records", finished.records}, {"recordStart", start}, {"recordEnd", qint64(end)},
                        {"tailBytes", scene.size() - end}, {"stringCount", qint64(count)}};
            }
            finished.header.insert("children", finished.records);
            groups.last().records.append(finished.header);
            continue;
        }
        if (end - pos < 8)
            return fail("Truncated record header");
        quint32 key = qFromLittleEndian<quint32>(scene.data() + pos);
        QString name;
        if (inlineNames) {
            if (key > 4096 || key > end - pos - 8)
                return fail("Truncated field name");
            name = QString::fromUtf8(scene.sliced(pos + 4, key));
            pos += key;
            key = 0;
        } else if (key >= names.size()) {
            return fail("Invalid field name index");
        } else {
            name = names[key];
        }
        const auto size = qFromLittleEndian<quint32>(scene.data() + pos + 4);
        pos += 8;
        QJsonObject node{{"offset", offset}, {"tag", tag}, {"name", name}};
        if (tag == 14) {
            if (size != 0 || groups.size() >= 128)
                return fail("Invalid group");
            groups.append(Group{node, {}});
            continue;
        }
        // A version 1 string (tag 4) is its length twice, then the characters.
        const bool inlineString = inlineNames && tag == 4;
        if (inlineString && size > 65536)
            return fail("Invalid string");
        const auto bytes = tag == 15 ? 4u : inlineString ? size + 4 : size;
        if (bytes > end - pos)
            return fail("Truncated record value");
        const auto data = scene.sliced(pos, bytes);
        if (inlineString) {
            node.insert("value", QString::fromUtf8(data.sliced(4)));
        } else if (tag == 24 && bytes == 4) {
            const auto index = qFromLittleEndian<quint32>(data.data());
            if (index >= names.size())
                return fail("Invalid string reference");
            node.insert("value", names[index]);
        } else if (tag == 15) {
            const auto relative = qFromLittleEndian<quint32>(data.data());
            if (relative > scene.size() - end)
                return fail("Array offset outside tail");
            node.insert("count", qint64(size));
            node.insert("tailOffset", qint64(relative));
            if (name == "featurePoints" && size == 2300) {
                // This FaceStretchVisual layout contains 115 indexed tuples of four floats.
                const qsizetype cursor = qsizetype(end) + relative;
                decodedArrayBytes += size;
                if (size > scene.size() - cursor || decodedArrayBytes > 2 * 1024 * 1024)
                    return fail("Invalid face stretch array");
                QJsonArray points;
                for (quint32 i = 0; i < size; i += 20) {
                    const auto *record = scene.data() + cursor + i;
                    points.append(QJsonObject{{"index", qint64(qFromLittleEndian<quint32>(record))},
                        {"values", QJsonArray{floatAt(record + 4), floatAt(record + 8),
                                              floatAt(record + 12), floatAt(record + 16)}}});
                }
                node.insert("value", points);
            } else if (name == "texCoords" || name == "maskCoords") {
                // The FaceSubVisual arrays store packed little-endian float pairs; count is bytes.
                const qsizetype cursor = qsizetype(end) + relative;
                if (size > scene.size() - cursor)
                    return fail("Truncated face texture coordinates");
                if (size == 600) {
                    decodedArrayBytes += size;
                    if (decodedArrayBytes > 2 * 1024 * 1024)
                        return fail("Too many texture coordinates");
                    QJsonArray points;
                    for (int i = 0; i < 75; ++i) {
                        const char *pair = scene.data() + cursor + i * 8;
                        points.append(QJsonArray{floatAt(pair), floatAt(pair + 4)});
                    }
                    node.insert("value", points);
                }
            } else if (name == "keys" && size <= 4096 &&
                       qint64(size) * 8 <= scene.size() - qint64(end) - relative) {
                // Step animation tracks store (float seconds, int value) pairs; count is keys.
                // Other track types may use this name with another layout, so this is
                // kept apart from "value" and the reader checks the track type.
                const qsizetype cursor = qsizetype(end) + relative;
                decodedArrayBytes += qint64(size) * 8;
                if (decodedArrayBytes > 2 * 1024 * 1024)
                    return fail("Too many animation keys");
                QJsonArray keys;
                for (quint32 i = 0; i < size; ++i) {
                    const char *pair = scene.data() + cursor + qsizetype(i) * 8;
                    keys.append(QJsonArray{floatAt(pair), qint64(qFromLittleEndian<qint32>(pair + 4))});
                }
                node.insert("stepKeys", keys);
            } else if (name == "defines") {
                qsizetype cursor = qsizetype(end) + relative;
                QJsonArray defines;
                for (quint32 i = 0; i < size; ++i) {
                    if (scene.size() - cursor < 4)
                        return fail("Truncated shader define length");
                    const auto length = qFromLittleEndian<quint32>(scene.data() + cursor);
                    cursor += 4;
                    decodedArrayBytes += 4 + qint64(length);
                    if (length > scene.size() - cursor || decodedArrayBytes > 2 * 1024 * 1024)
                        return fail("Invalid shader define size");
                    defines.append(QString::fromUtf8(scene.sliced(cursor, length)));
                    cursor += length;
                }
                node.insert("value", defines);
            }
        } else if (tag == 1 && bytes == 1) {
            node.insert("value", data[0] != 0);
        } else if ((tag == 2 || tag == 6) && bytes == 4) {
            node.insert("value", qint64(qFromLittleEndian<quint32>(data.data())));
        } else if (tag == 3 && bytes == 4) {
            node.insert("value", floatAt(data.data()));
        } else if (tag >= 7 && tag <= 12 && bytes % 4 == 0 && bytes <= 64) {
            QJsonArray floats;
            for (quint32 i = 0; i < bytes; i += 4)
                floats.append(floatAt(data.data() + i));
            node.insert("value", floats);
        } else {
            node.insert("hex", QString::fromLatin1(data.toByteArray().toHex()));
        }
        groups.last().records.append(node);
        pos += bytes;
    }
    return fail("Missing group terminator");
}
