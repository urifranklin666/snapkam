#pragma once

#include <QDir>
#include <QFutureWatcher>
#include <QObject>
#include <QProcess>
#include <QVariantList>

struct CatalogImport {
    bool success;
    QString message;
    // On success: the Lens's ID, its name, and where its archive was saved.
    QString id = {}, name = {}, path = {};
};

class LensManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool serverRunning READ serverRunning NOTIFY stateChanged)
    Q_PROPERTY(bool cameraRunning READ cameraRunning NOTIFY stateChanged)
    Q_PROPERTY(bool importing READ importing NOTIFY stateChanged)
    Q_PROPERTY(QString status READ status NOTIFY stateChanged)
    Q_PROPERTY(QVariantList lenses READ lenses NOTIFY catalogChanged)
    Q_PROPERTY(int cachedPackageCount READ cachedPackageCount NOTIFY catalogChanged)
    Q_PROPERTY(QString defaultDevice READ defaultDevice CONSTANT)
    Q_PROPERTY(QString accent READ accent NOTIFY accentChanged)
public:
    explicit LensManager(QDir workspace);
    ~LensManager() override;
    bool serverRunning() const { return server.state() != QProcess::NotRunning; }
    bool cameraRunning() const { return camera.state() != QProcess::NotRunning; }
    bool importing() const { return importer.isRunning(); }
    QString status() const { return message; }
    QVariantList lenses() const;
    int cachedPackageCount() const;
    QString defaultDevice() const;
    QString accent() const { return themeAccent; }
    Q_INVOKABLE void toggleServer();
    Q_INVOKABLE void toggleCamera(const QString &device, const QString &resolution, bool output, bool gpuUi);
    Q_INVOKABLE void importLink(const QString &link);
signals:
    void stateChanged();
    void catalogChanged();
    void accentChanged();
private:
    void setStatus(const QString &value);
    QDir workspace;
    QDir library;
    QProcess server, camera;
    QFutureWatcher<CatalogImport> importer;
    QString message;
    QString themeAccent;
};

CatalogImport importIntoLensCatalog(const QString &link, const QDir &library);
// The same for a Lens on this computer: a Lens studio project folder (lens.asset, with its
// name in project.json) or a Lens archive. Importing the same project again replaces it.
CatalogImport importFileIntoLensCatalog(const QString &path, const QDir &library);
// The same for a Lens from Jaku's Discover search: its listing gives the id,
// name, creator and deeplink, and the package comes from the archive's unlock
// endpoint.
CatalogImport importJakuIntoLensCatalog(const QJsonObject &listing, const QDir &library);
// Takes a Lens out of the library: its catalog entry, unlock record, archive,
// preview picture and kinds. Only a bare archive name under the library's
// assets/ is deleted. False with `error` set when the catalog cannot be read,
// is busy, or has no such Lens.
bool removeFromLensCatalog(const QString &id, const QDir &library, QString &error);
// Works out an imported Lens's kinds and draws its preview picture, with the project's
// tools (tools/lens_tags.py, tools/lens_thumbnails.py), so the browser can show and sort
// it. Waits for them (some seconds). Returns false when the tools are not there or fail;
// the Lens is usable either way.
bool describeCatalogLens(const QDir &workspace, const QString &id);
