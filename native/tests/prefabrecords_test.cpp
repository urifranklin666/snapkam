// Decode the prefab payloads of the cached Lens 33199010875. The asset is
// local (not in the repository), so the test reports a skip when it is absent.
#include "lensarchive.h"
#include "prefabrecords.h"
#include "sceneaccess.h"
#include "scenerecords.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <cstdio>

using namespace scene;

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL %s\n", what);
    }
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QDir assets(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../../runtime/ravenous-catalog/assets"));
    const QStringList files = assets.entryList({"33199010875-*.asset"}, QDir::Files);
    if (files.isEmpty()) {
        std::puts("prefab record tests skipped: the cached Lens is not present");
        return 0;
    }
    QFile archive(assets.filePath(files.first()));
    check(archive.open(QIODevice::ReadOnly), "the Lens archive opens");
    if (!archive.isOpen())
        return 1;
    const QByteArray bytes = archive.readAll();
    QString error;
    const QByteArray scene = archiveMember(bytes, "scene.scn", 16 * 1024 * 1024);
    check(!scene.isEmpty(), "the Lens has a scene");
    const QJsonObject tree = decodeSceneRecords(scene, error);
    check(tree.value("records").toArray().size() > 0, "the scene decodes");
    const qint64 recordEnd = tree.value("recordEnd").toInteger(-1);
    check(recordEnd > 0 && recordEnd <= scene.size(), "the scene has a record end");

    int prefabs = 0, decoded = 0, objects = 0;
    for (const auto &entry : group(tree.value("records").toArray(), "assets")) {
        const auto asset = entry.toObject().value("children").toArray();
        if (value(asset, "type") != "Asset.ObjectPrefab")
            continue;
        ++prefabs;
        const QJsonObject data = field(asset, "data");
        QString prefabError;
        const QJsonObject prefab = decodePrefabRecords(scene, recordEnd, data, prefabError);
        const QJsonArray records = prefab.value("records").toArray();
        // The payload is one object's field records (uid, type, position, components,
        // children), not a scene root with a sceneobjects group.
        if (!value(records, "uid").isEmpty() && !group(records, "components").isEmpty()) {
            ++decoded;
            ++objects;
        } else {
            std::fprintf(stderr, "prefab %s: %s\n", qPrintable(value(asset, "name")), qPrintable(prefabError));
        }
    }
    check(prefabs > 0, "the Lens carries prefab assets");
    check(decoded == prefabs, "every prefab payload decodes");
    check(objects > 0, "each prefab payload is an object with components");

    if (failures)
        return 1;
    std::printf("prefab record tests passed (%d prefabs, %d scene objects)\n", prefabs, objects);
    return 0;
}
