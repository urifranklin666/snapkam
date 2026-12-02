#include "prefabrecords.h"

#include <QJsonArray>

#include "scenerecords.h"

QJsonObject decodePrefabRecords(QByteArrayView scene, qint64 recordEnd, const QJsonObject &data, QString &error)
{
    const qint64 count = data.value("count").toInteger(-1);
    const qint64 tailOffset = data.value("tailOffset").toInteger(-1);
    if (count <= 0 || count > 64 * 1024 * 1024) {
        error = QStringLiteral("Prefab data has an invalid size: %1").arg(count);
        return {};
    }
    if (tailOffset < 0 || recordEnd < 0 || recordEnd > scene.size()) {
        error = QStringLiteral("Prefab data lies outside the scene tail.");
        return {};
    }
    const qint64 start = recordEnd + tailOffset;
    if (start < recordEnd || start > scene.size() || count > scene.size() - start) {
        error = QStringLiteral("Prefab data at %1+%2 is outside the scene.").arg(recordEnd).arg(tailOffset);
        return {};
    }
    return decodeSceneRecords(scene.sliced(start, count), error);
}

QJsonArray withPrefabObjects(QJsonArray records, QByteArrayView scene, qint64 recordEnd)
{
    for (qsizetype i = 0; i < records.size(); ++i) {
        QJsonObject node = records.at(i).toObject();
        if (node.value("name") != "assets")
            continue;
        QJsonArray assets = node.value("children").toArray();
        for (qsizetype a = 0; a < assets.size(); ++a) {
            QJsonObject asset = assets.at(a).toObject();
            QJsonArray fields = asset.value("children").toArray();
            QString type;
            QJsonObject data;
            for (const auto &entry : std::as_const(fields)) {
                const QJsonObject field = entry.toObject();
                if (field.value("name") == "type")
                    type = field.value("value").toString();
                else if (field.value("name") == "data")
                    data = field;
            }
            if (type != "Asset.ObjectPrefab" && type != "Asset.Prefab")
                continue;
            QString problem;
            const QJsonArray object = decodePrefabRecords(scene, recordEnd, data, problem).value("records").toArray();
            if (object.isEmpty())
                continue;
            fields.append(QJsonObject{{"name", "prefabObject"}, {"children", QJsonArray{QJsonObject{{"name", ""}, {"children", object}}}}});
            asset.insert("children", fields);
            assets.replace(a, asset);
        }
        node.insert("children", assets);
        records.replace(i, node);
    }
    return records;
}
