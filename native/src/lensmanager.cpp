#include "lensmanager.h"
#include "platformpaths.h"
#include "lenslink.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
#include <QSaveFile>
#include <QRegularExpression>
#include <QTimer>
#include <QtConcurrentRun>

namespace {
QJsonObject readCatalog(const QDir &library, bool &ok)
{
    QFile file(library.filePath("catalog.json"));
    ok = !file.exists();
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const auto json = QJsonDocument::fromJson(file.readAll());
    ok = json.isObject();
    return json.object();
}

bool save(const QString &path, const QByteArray &bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

void stop(QProcess &process)
{
    if (process.state() == QProcess::NotRunning)
        return;
    process.terminate();
    if (!process.waitForFinished(6500)) {
        process.kill();
        process.waitForFinished();
    }
}
}

namespace {
// Puts an archive and its catalog entry into the library, in place of an earlier one with the same number.
CatalogImport storeInLensCatalog(const QByteArray &archive, const QString &name, const QJsonObject &entry, QJsonObject unlock,
                                 const QDir &library)
{
    if (!library.mkpath("assets"))
        return {false, QObject::tr("Could not create the catalog assets folder.")};
    QLockFile lock(library.filePath("catalog.lock"));
    if (!lock.tryLock(2000))
        return {false, QObject::tr("The Lens catalog is busy.")};
    bool valid;
    auto catalog = readCatalog(library, valid);
    if (!valid)
        return {false, QObject::tr("The existing Lens catalog could not be read.")};
    const auto id = entry.value("unlockable_id").toString();
    const auto filename = id + '-' + QString::fromLatin1(QCryptographicHash::hash(
        archive, QCryptographicHash::Sha256).toHex()) + ".asset";
    if (!save(library.filePath("assets/" + filename), archive))
        return {false, QObject::tr("Could not save the Lens archive.")};
    auto entries = catalog.value("lenses").toArray();
    int index = 0;
    while (index < entries.size() && entries.at(index).toObject().value("unlockable_id").toVariant().toString() != id)
        ++index;
    if (index == entries.size())
        entries.append(entry);
    else
        entries.replace(index, entry);
    auto unlocks = catalog.value("unlocks").toObject();
    // An earlier archive of this Lens (another build of a project) is not kept.
    const QString earlier = unlocks.value(id).toObject().value("asset").toString();
    if (!earlier.isEmpty() && earlier != filename && earlier.startsWith(id + '-') && !earlier.contains('/'))
        QFile::remove(library.filePath("assets/" + earlier));
    unlock.remove("lens_url");
    unlock.insert("asset", filename);
    unlocks.insert(id, unlock);
    catalog.insert("lenses", entries);
    catalog.insert("unlocks", unlocks);
    if (!save(library.filePath("catalog.json"), QJsonDocument(catalog).toJson()))
        return {false, QObject::tr("Could not save the Lens catalog.")};
    return {true, QObject::tr("Imported %1 into the local catalog.").arg(name), id, name,
            QDir::cleanPath(library.filePath("assets/" + filename))};
}
}

CatalogImport importIntoLensCatalog(const QString &link, const QDir &library)
{
    const auto page = snapchatLensPage(QUrl(link.trimmed()));
    if (page.isEmpty())
        return {false, QObject::tr("Enter a Snapchat Lens share link.")};
    QString name, error;
    QJsonObject entry, unlock;
    const auto archive = downloadLensArchive(page, name, error, &entry, &unlock);
    if (archive.isEmpty())
        return {false, error};
    return storeInLensCatalog(archive, name, entry, unlock, library);
}

CatalogImport importJakuIntoLensCatalog(const QJsonObject &listing, const QDir &library)
{
    const auto id = listing.value("id").toString();
    if (id.isEmpty())
        return {false, QObject::tr("That Lens has no id.")};
    const QString name = listing.value("name").toString().isEmpty() ? id : listing.value("name").toString();
    QString error;
    QJsonObject entry, unlock;
    const auto archive = downloadJakuLens(id, name, listing.value("creator").toString(),
                                          listing.value("deeplink").toString(), error, &entry, &unlock);
    if (archive.isEmpty())
        return {false, error};
    return storeInLensCatalog(archive, name, entry, unlock, library);
}

bool removeFromLensCatalog(const QString &id, const QDir &library, QString &error)
{
    if (id.isEmpty() || id.contains('/')) {
        error = QObject::tr("That is not a Lens id.");
        return false;
    }
    QLockFile lock(library.filePath("catalog.lock"));
    if (!lock.tryLock(2000)) {
        error = QObject::tr("The Lens catalog is busy.");
        return false;
    }
    bool valid;
    auto catalog = readCatalog(library, valid);
    if (!valid) {
        error = QObject::tr("The existing Lens catalog could not be read.");
        return false;
    }
    auto entries = catalog.value("lenses").toArray();
    auto unlocks = catalog.value("unlocks").toObject();
    qsizetype index = 0;
    while (index < entries.size() && entries.at(index).toObject().value("unlockable_id").toVariant().toString() != id)
        ++index;
    if (index == entries.size()) {
        error = QObject::tr("That Lens is not in the library.");
        return false;
    }
    const QString asset = unlocks.value(id).toObject().value("asset").toString();
    entries.removeAt(index);
    unlocks.remove(id);
    catalog.insert("lenses", entries);
    catalog.insert("unlocks", unlocks);
    if (!save(library.filePath("catalog.json"), QJsonDocument(catalog).toJson())) {
        error = QObject::tr("Could not save the Lens catalog.");
        return false;
    }
    // The archive, only when the catalog names a plain file of this Lens inside
    // the library: a catalog is data, and must not be able to delete elsewhere.
    if (!asset.isEmpty() && !asset.contains('/') && asset.startsWith(id + '-'))
        QFile::remove(library.filePath("assets/" + asset));
    // The preview picture and the kinds are beside the catalog folder.
    const QDir runtime = QFileInfo(library.absolutePath()).dir();
    QFile::remove(runtime.filePath("lens-thumbnails/" + id + ".jpg"));
    const QString tagsPath = runtime.filePath("lens-tags.json");
    QByteArray tagsData;
    {
        QFile tags(tagsPath);
        if (tags.open(QIODevice::ReadOnly) && tags.size() < 16 * 1024 * 1024)
            tagsData = tags.readAll();
    }
    if (!tagsData.isEmpty()) {
        auto known = QJsonDocument::fromJson(tagsData).object();
        if (known.contains(id)) {
            known.remove(id);
            QSaveFile tags(tagsPath);
            if (tags.open(QIODevice::WriteOnly)) {
                tags.write(QJsonDocument(known).toJson());
                tags.commit();
            }
        }
    }
    return true;
}

CatalogImport importFileIntoLensCatalog(const QString &path, const QDir &library)
{
    // A project folder from the Lens studio (project.json beside lens.asset), or an archive by itself.
    const QFileInfo given(path);
    const QString assetPath = given.isDir() ? QDir(path).filePath("lens.asset") : path;
    QFile file(assetPath);
    if (!file.open(QIODevice::ReadOnly))
        return {false, QObject::tr("Could not read %1.").arg(assetPath)};
    const QByteArray archive = file.readAll();
    if (!archive.startsWith("PK") && !archive.startsWith(QByteArrayView("LZC\0", 4)))
        return {false, QObject::tr("%1 is not a Lens archive.").arg(assetPath)};
    const QDir folder = given.isDir() ? QDir(path) : given.dir();
    QJsonObject project;
    if (QFile about(folder.filePath("project.json")); about.open(QIODevice::ReadOnly))
        project = QJsonDocument::fromJson(about.readAll()).object();
    QString name = project.value("name").toString().trimmed();
    if (name.isEmpty())
        name = given.isDir() ? given.fileName() : given.completeBaseName();
    // A number of its own that stays the same for the same project, so that importing again
    // replaces the Lens: a 9 and fourteen digits from the project's slug (or the file's name).
    // Lenses from Snapchat have eleven digits.
    const QString key = project.value("slug").toString(given.isDir() ? given.fileName() : given.completeBaseName());
    const QByteArray digest = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256);
    quint64 number = 0;
    for (int i = 0; i < 8; ++i)
        number = number << 8 | quint8(digest.at(i));
    const QString id = '9' + QString::number(number % Q_UINT64_C(100000000000000)).rightJustified(14, '0');
    const QJsonObject entry{{"deeplink", ""}, {"lens_name", name}, {"lens_status", "Live"}, {"unlockable_id", id},
                            {"user_display_name", project.value("author").toString(QObject::tr("Made here"))}};
    const QJsonObject unlock{{"lens_id", id}, {"lens_name", name}, {"local", true}};
    return storeInLensCatalog(archive, name, entry, unlock, library);
}

bool describeCatalogLens(const QDir &workspace, const QString &id)
{
    static const QRegularExpression digits(QStringLiteral("\\A[0-9]{1,20}\\z"));
    if (!digits.match(id).hasMatch())
        return false;
    bool good = true;
    for (const char *tool : {"tools/lens_tags.py", "tools/lens_thumbnails.py"}) {
        if (!QFile::exists(workspace.filePath(tool)))
            return false;
        QProcess process;
        process.setWorkingDirectory(workspace.absolutePath());
        process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process.setStandardOutputFile(QProcess::nullDevice());
        // An import may replace a Lens that already has a preview picture, so the picture is made again.
        QStringList arguments{workspace.filePath(tool)};
        if (QByteArrayView(tool).endsWith("lens_thumbnails.py"))
            arguments.append("--force");
        arguments.append(id);
        process.start(Paths::systemPython(), arguments);
        good = process.waitForFinished(180000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0 && good;
    }
    return good;
}

LensManager::LensManager(QDir workspace)
    : workspace(std::move(workspace)), library(this->workspace.filePath("runtime/ravenous-catalog"))
{
    server.setWorkingDirectory(this->workspace.absolutePath());
    camera.setWorkingDirectory(this->workspace.absolutePath());
    server.setProcessChannelMode(QProcess::MergedChannels);
    camera.setProcessChannelMode(QProcess::MergedChannels);
    auto watch = [this](QProcess &process, const QString &name) {
        connect(&process, &QProcess::stateChanged, this, &LensManager::stateChanged);
        connect(&process, &QProcess::errorOccurred, this, [this, &process, name] {
            setStatus(tr("%1: %2").arg(name, process.errorString()));
        });
        connect(&process, &QProcess::readyReadStandardOutput, this, [this, &process, name] {
            const auto lines = QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed().split('\n');
            if (!lines.isEmpty() && !lines.last().startsWith("127.0.0.1 - "))
                setStatus(tr("%1: %2").arg(name, lines.last()));
        });
        connect(&process, &QProcess::finished, this, [this, name](int code, QProcess::ExitStatus) {
            if (code == 0 || message.isEmpty())
                setStatus(tr("%1 stopped.").arg(name));
        });
    };
    watch(server, tr("Server"));
    watch(camera, tr("Snap Camera"));
    auto *catalogWatcher = new QFileSystemWatcher(this);
    catalogWatcher->addPaths({library.absolutePath(), library.filePath("assets")});
    connect(catalogWatcher, &QFileSystemWatcher::directoryChanged, this, &LensManager::catalogChanged);
    connect(&importer, &QFutureWatcher<QString>::finished, this, [this] {
        setStatus(importer.result().message);
        emit catalogChanged();
    });
    const auto refreshTheme = [this] {
        static const QRegularExpression pattern(R"re(^\s*accent\s*=\s*"(#[0-9a-fA-F]{6})")re",
            QRegularExpression::MultilineOption);
        const auto state = qEnvironmentVariable("XDG_STATE_HOME", QDir::homePath() + "/.local/state");
        QFile file(state + "/omarchy/current/theme/colors.toml");
        const auto value = file.open(QIODevice::ReadOnly)
            ? pattern.match(QString::fromUtf8(file.readAll())).captured(1) : QString();
        const auto color = value.isEmpty() ? QStringLiteral("#FFD60A") : value;
        if (themeAccent != color) {
            themeAccent = color;
            emit accentChanged();
        }
    };
    auto *themeTimer = new QTimer(this);
    connect(themeTimer, &QTimer::timeout, this, refreshTheme);
    themeTimer->start(1000);
    refreshTheme();
}

LensManager::~LensManager()
{
    stop(camera);
    stop(server);
    importer.waitForFinished();
}

void LensManager::setStatus(const QString &value)
{
    message = value;
    emit stateChanged();
}

QVariantList LensManager::lenses() const
{
    bool valid;
    return readCatalog(library, valid).value("lenses").toArray().toVariantList();
}

int LensManager::cachedPackageCount() const
{
    QFile manifest(library.filePath("assets/browser-imports.json"));
    if (!manifest.open(QIODevice::ReadOnly))
        return 0;
    return QJsonDocument::fromJson(manifest.readAll()).object().size();
}

QString LensManager::defaultDevice() const
{
    QDir devices("/sys/class/video4linux");
    for (const auto &device : devices.entryList({"video*"}, QDir::Dirs)) {
        QFile name(devices.filePath(device + "/name"));
        if (name.open(QIODevice::ReadOnly) && name.readAll().trimmed() == "HiJakk")
            return "/dev/" + device;
    }
    return QStringLiteral("/dev/video0");
}

void LensManager::toggleServer()
{
    if (serverRunning()) {
        if (cameraRunning()) {
            setStatus(tr("Stop Snap Camera before stopping its catalog server."));
            return;
        }
        server.terminate();
        return;
    }
    bool valid;
    readCatalog(library, valid);
    const auto path = library.filePath("catalog.json");
    if (!valid || !library.mkpath("assets") ||
        (!QFile::exists(path) && !save(path, QByteArrayLiteral("{\"lenses\":[],\"unlocks\":{}}")))) {
        setStatus(tr("Could not open the local Lens catalog."));
        return;
    }
    server.start("python3", {"-u", "server/server.py", "--offline", "--catalog", path,
                            "--assets", library.filePath("assets")});
}

void LensManager::toggleCamera(const QString &device, const QString &resolution, bool output, bool gpuUi)
{
    if (cameraRunning()) {
        camera.terminate();
        return;
    }
    if (!serverRunning())
        toggleServer();
    if (!serverRunning())
        return;
    QStringList args{"--external-server", "--vulkan", "--resolution", resolution};
    if (device == "test")
        args << "--test-pattern";
    else
        args << "--device" << device;
    if (!output)
        args << "--preview-only";
    if (gpuUi)
        args << "--gpu-ui";
    camera.start(workspace.filePath("snapcam"), args);
}

void LensManager::importLink(const QString &link)
{
    if (importing())
        return;
    importer.setFuture(QtConcurrent::run(importIntoLensCatalog, link, library));
    setStatus(tr("Looking up the Lens and downloading its archive…"));
}
