#pragma once

#include <QByteArrayView>
#include <QJsonObject>

QJsonObject decodeSceneRecords(QByteArrayView scene, QString &error);
