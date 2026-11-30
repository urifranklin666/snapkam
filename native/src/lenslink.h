#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QUrl>

QUrl snapchatLensPage(const QUrl &shareLink);
QByteArray downloadLensArchive(const QUrl &page, QString &name, QString &error,
    QJsonObject *catalogEntry = nullptr, QJsonObject *unlockRecord = nullptr);
