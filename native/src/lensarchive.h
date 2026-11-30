#pragma once

#include "lensframe.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

bool resolveLookupPass(QByteArrayView scene, QByteArray &shader, QByteArray &texture);
QByteArray archivedLookupPng(const QString &path, QString &error, LensSettings *effects = nullptr);
// Reads one named ZIP member up to `limit` bytes; empty when missing, duplicated, or too large.
QByteArray archiveMember(const QByteArray &zipData, const QByteArray &name, int limit);
