#pragma once

#include <QByteArrayView>
#include <QJsonArray>
#include <QJsonObject>

// Decode the scene tree an Asset.ObjectPrefab carries in its `data` record.
//
// `recordEnd` is the scene's recordEnd (from decodeSceneRecords), `data` is
// the prefab asset's `data` node with `count` and `tailOffset`. The payload is
// a complete version 2 scene record stream (header, string table, records) at
// `scene[recordEnd + tailOffset .. +count]`, so it decodes with the same
// reader as scene.scn. The records are one object's fields (uid, type,
// position, rotation, scale, components, children), not a scene root with a
// `sceneobjects` group. Returns the same object shape as decodeSceneRecords:
// {records, recordStart, recordEnd, tailBytes, stringCount}.
QJsonObject decodePrefabRecords(QByteArrayView scene, qint64 recordEnd, const QJsonObject &data, QString &error);

// The scene's records with, on each prefab asset whose payload decodes, a group `prefabObject`
// holding the one object the prefab carries, in the shape of an entry of `sceneobjects`. The
// script host describes prefabs from this, as it gets the records and not the scene file.
QJsonArray withPrefabObjects(QJsonArray records, QByteArrayView scene, qint64 recordEnd);
