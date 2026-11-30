#pragma once

#include <QJsonArray>
#include <QJsonObject>

namespace scene {
inline QJsonObject field(const QJsonArray &records, const QString &name)
{
    QJsonObject result;
    for (const auto &record : records) {
        const auto node = record.toObject();
        if (node.value("name").toString() == name) {
            if (!result.isEmpty())
                return {};
            result = node;
        }
    }
    return result;
}

inline QJsonArray group(const QJsonArray &records, const QString &name)
{
    return field(records, name).value("children").toArray();
}

inline QString value(const QJsonArray &records, const QString &name)
{
    return field(records, name).value("value").toString();
}

inline QString filePath(const QJsonArray &provider)
{
    return value(group(provider, "fileinfo"), "path");
}
}
