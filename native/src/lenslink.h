#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QUrl>

QUrl snapchatLensPage(const QUrl &shareLink);
QByteArray downloadLensArchive(const QUrl &page, QString &name, QString &error,
    QJsonObject *catalogEntry = nullptr, QJsonObject *unlockRecord = nullptr);
// The package for a Lens listed by Jaku's Discover search, by its id and with
// the listing's name, creator and deeplink for the catalog entry.
QByteArray downloadJakuLens(const QString &id, const QString &name, const QString &creator, const QString &deeplink,
    QString &error, QJsonObject *catalogEntry = nullptr, QJsonObject *unlockRecord = nullptr);
