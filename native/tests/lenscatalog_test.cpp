#include "lensmanager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <cstdio>
#include <cstdlib>

// Taking a Lens out of the library: the entry, unlock record, archive, picture
// and kinds go; another Lens stays; a catalog cannot delete outside the assets
// folder; an unknown id is refused.

namespace {
int failures = 0;
void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}
bool write(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
bool exists(const QString &path)
{
    return QFile::exists(path);
}
QByteArray catalog(const QString &assets = {})
{
    QJsonArray lenses{
        QJsonObject{{"unlockable_id", "111"}, {"lens_name", "One"}, {"user_display_name", "Ann"}},
        QJsonObject{{"unlockable_id", "222"}, {"lens_name", "Two"}, {"user_display_name", "Bob"}},
        QJsonObject{{"unlockable_id", "333"}, {"lens_name", "Three"}, {"user_display_name", "Cid"}},
    };
    QJsonObject unlocks{
        {"111", QJsonObject{{"asset", assets.isEmpty() ? "111-abc.asset" : assets}}},
        {"222", QJsonObject{{"asset", "222-def.asset"}}},
        {"333", QJsonObject{{"asset", "../outside.asset"}}},
    };
    return QJsonDocument(QJsonObject{{"lenses", lenses}, {"unlocks", unlocks}}).toJson();
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    const QString runtime = temp.path() + "/runtime";
    const QString library = runtime + "/ravenous-catalog";
    check(QDir().mkpath(library + "/assets"), "the catalog folders");
    check(QDir().mkpath(runtime + "/lens-thumbnails"), "the picture folder");
    check(write(library + "/catalog.json", catalog()), "a catalog");
    for (const char *name : {"111-abc.asset", "222-def.asset"})
        check(write(library + "/assets/" + name, "x"), "an archive");
    for (const char *id : {"111", "222", "333"})
        check(write(runtime + "/lens-thumbnails/" + QString(id) + ".jpg", "x"), "a picture");
    check(write(runtime + "/outside.asset", "keep me"), "a file outside the catalog");
    check(write(runtime + "/lens-tags.json",
                QJsonDocument(QJsonObject{{"111", QJsonObject{{"tags", QJsonArray{"mask"}}}}, {"222", QJsonObject{}}}).toJson()),
          "kinds");

    QString error;
    check(removeFromLensCatalog("111", QDir(library), error), "a Lens is removed");
    check(!exists(library + "/assets/111-abc.asset"), "its archive is gone");
    check(exists(library + "/assets/222-def.asset"), "another Lens's archive stays");
    check(!exists(runtime + "/lens-thumbnails/111.jpg"), "its picture is gone");
    check(exists(runtime + "/lens-thumbnails/222.jpg"), "another Lens's picture stays");
    {
        QFile file(library + "/catalog.json");
        check(file.open(QIODevice::ReadOnly), "the catalog is read back");
        const auto root = QJsonDocument::fromJson(file.readAll()).object();
        check(root.value("lenses").toArray().size() == 2, "two Lenses stay");
        check(!root.value("unlocks").toObject().contains("111"), "its unlock record is gone");
        QFile tags(runtime + "/lens-tags.json");
        check(tags.open(QIODevice::ReadOnly), "the kinds are read back");
        check(!QJsonDocument::fromJson(tags.readAll()).object().contains("111"), "its kinds are gone");
    }

    check(!removeFromLensCatalog("111", QDir(library), error) && !error.isEmpty(), "removing it again is refused");
    check(removeFromLensCatalog("333", QDir(library), error), "the Lens with an outside archive name is removed");
    check(exists(runtime + "/outside.asset"), "but the file it named outside the catalog is kept");

    if (failures)
        return 1;
    printf("lens catalog tests passed\n");
    return 0;
}
