#include "scenerecords.h"
#include <QPair>
#include <QHash>
#include <functional>
#include <chrono>
#include <thread>
#include <atomic>
#include <QJsonDocument>
#include "lensrenderer.h"
#include "lenslink.h"
#include "lensmanager.h"
#include "lensmaterial.h"
#include "facetracker.h"
#include "candidefit.h"
#include "gpulensrenderer.h"
#include "gpupass.h"
#include "segmenter.h"
#include "effectstage.h"
#include "platformpaths.h"
#include "resourcefetch.h"
#include "lensdiscover.h"
#include <QDesktopServices>
#include <QFileSystemWatcher>
#include "lensarchive.h"
#include "lensscript.h"
#include "scenerecords.h"

#include <QCamera>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QGuiApplication>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QAudioOutput>
#include <QMediaPlayer>
#include <QSaveFile>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QTemporaryFile>
#include <QUrl>
#include <QVideoSink>
#include <cstdio>
#include <cmath>
#include <memory>
#include <utility>
#ifdef Q_OS_WIN
#include "windowscamera.h"
#else
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

struct LensImport {
    std::shared_ptr<LensRenderer> renderer;
    QString name;
    QString error;
    QString path; // of a Lens that was added to the catalog
};

class CameraController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QStringList sources READ sources NOTIFY sourcesChanged)
    Q_PROPERTY(QString status MEMBER status NOTIFY statusChanged)
    Q_PROPERTY(bool publishing READ publishing NOTIFY publishingChanged)
    Q_PROPERTY(QString faceStatus READ faceStatus NOTIFY lensChanged)
    Q_PROPERTY(bool hasColorLut READ hasColorLut NOTIFY lensChanged)
    Q_PROPERTY(QString lensName READ lensName NOTIFY lensChanged)
    Q_PROPERTY(QString lensLook READ lensLook NOTIFY lensChanged)
    Q_PROPERTY(QString importStatus MEMBER importStatus NOTIFY importChanged)
    Q_PROPERTY(bool importing READ importing NOTIFY importChanged)
    Q_PROPERTY(double colorIntensity READ colorIntensity WRITE setColorIntensity)
    Q_PROPERTY(double retouchIntensity READ retouchIntensity WRITE setRetouchIntensity NOTIFY retouchIntensityChanged)
    Q_PROPERTY(QString accent MEMBER accent NOTIFY accentChanged)
    // SnapKam's own effects (see effectstage.h). effects: one map per effect there is, with id,
    // name and custom (true for the user's own files). effectLayers: the ones in use, first
    // drawn first, each with id, name, where (0 everything, 1 the person, 2 the background)
    // and amount (0 to 1). effectName: their names in one line, "" when none is on.
    Q_PROPERTY(QVariantList effects READ effectList NOTIFY effectsChanged)
    Q_PROPERTY(QVariantList effectLayers READ effectLayers NOTIFY effectChanged)
    Q_PROPERTY(QString effectName READ effectName NOTIFY effectChanged)
    Q_PROPERTY(int mostEffects READ mostEffects CONSTANT)
    Q_PROPERTY(QString effectStatus MEMBER effectStatus NOTIFY effectStatusChanged)
    // The desktop theme's background and text colours; the interface takes its own from them.
    Q_PROPERTY(QString ground MEMBER ground NOTIFY accentChanged)
    Q_PROPERTY(QString tint MEMBER tint NOTIFY accentChanged)
    // The local catalog for the Lens browser: one map per Lens with id, name,
    // creator, path, thumbnail (a file URL, perhaps of a file not made yet), tags (kinds, from
    // tools/lens_tags.py: mask, 3d, warp, eyes, overlay, filter) and complete (false when the
    // engine is known to skip part of it).
    Q_PROPERTY(QVariantList lenses READ lenses NOTIFY lensesChanged)
    // Jaku's Lens archive for the Discover page: search, shelves and their
    // Lenses, and previews (see lensdiscover.h).
    Q_PROPERTY(LensDiscover *discover READ discover CONSTANT)
    // IDs of the starred Lenses, and of those used lately, the latest first.
    Q_PROPERTY(QStringList favoriteIds READ favoriteIds NOTIFY marksChanged)
    Q_PROPERTY(QStringList recentIds READ recentIds NOTIFY marksChanged)
    Q_PROPERTY(QString lensCreator READ lensCreator NOTIFY lensChanged)
    Q_PROPERTY(QString lensPath READ lensPath NOTIFY lensChanged)
    // The client's hint caption ("OPEN YOUR MOUTH"), from the Lens's HintsComponent.
    Q_PROPERTY(QString lensHint READ lensHint NOTIFY hintChanged)
    Q_PROPERTY(bool lensHintVisible READ lensHintVisible NOTIFY hintChanged)
    // A Lens whose materials take a picture from the user (ImagePicker).
    Q_PROPERTY(bool lensNeedsPhoto READ lensNeedsPhoto NOTIFY photoChanged)
    Q_PROPERTY(bool lensPhotoPicked READ lensPhotoPicked NOTIFY photoChanged)
    Q_PROPERTY(bool gpuEngine READ gpuEngine CONSTANT)
    // V4L2 loopback devices found on this machine ("/dev/videoN"), their names
    // for display, and the one the virtual camera writes to.
    Q_PROPERTY(QStringList outputDevices READ outputDevices NOTIFY outputDevicesChanged)
    Q_PROPERTY(QStringList outputDeviceNames READ outputDeviceNames NOTIFY outputDevicesChanged)
    Q_PROPERTY(QString outputDevice READ outputDevice WRITE setOutputDevice NOTIFY outputDevicesChanged)
    // True on Windows, where the virtual camera is the SnapKam camera the installer registered.
    Q_PROPERTY(bool windowsCamera READ windowsCamera CONSTANT)
    // The face model, and Snap's resource files where the program has no own (tools/
    // fetch_snap_resources.py): whether they are here, whether the download runs, what it
    // is doing, and how far it is (0 to 1, negative when not known).
    Q_PROPERTY(bool lensResourcesReady READ lensResourcesReady NOTIFY resourcesChanged)
    Q_PROPERTY(bool fetchingResources READ fetchingResources NOTIFY resourcesChanged)
    Q_PROPERTY(QString resourceStatus MEMBER resourceStatus NOTIFY resourcesChanged)
    Q_PROPERTY(double resourceProgress MEMBER resourceProgress NOTIFY resourcesChanged)

public:
    QImage still; // --still: shown in place of the test pattern
    CameraController(std::shared_ptr<LensRenderer> initial, const QString &archive,
                     const QString &faceModel, const QString &coreResources, const QString &colorMask)
        : renderer(std::move(initial)), activeLens(QFileInfo(archive).fileName()),
          faceModel(faceModel), coreResources(coreResources), colorMask(colorMask),
          gradeAmount(renderer->colorIntensity), retouchAmount(renderer->retouchIntensity)
    {
        animationClock.start();
        hintTimer.setSingleShot(true);
        connect(&hintTimer, &QTimer::timeout, this, [this] {
            hintShown = false;
            currentHint.clear();
            emit hintChanged();
        });
        renderThread.setMaxThreadCount(1);
        connect(&rendered, &QFutureWatcher<QImage>::finished, this, [this] {
            rendering = false;
            if (activeGeneration == sourceGeneration)
                publishFrame(rendered.result());
            playSounds();
            showHints();
            showPhotos();
            if (!pendingFrame.isNull())
                startRender();
        });
        connect(&imported, &QFutureWatcher<LensImport>::finished, this, [this] {
            auto result = imported.result();
            if (result.renderer) {
                // An in-flight frame keeps its old renderer until the job finishes.
                ++sourceGeneration;
                clearSounds();
                renderer = std::move(result.renderer);
                if (renderer)
                    renderer->setPickedImage(QString(), QImage());
                photoNeeded = renderer && renderer->needsPhoto();
                photoPicked = false;
                photoTexture.clear();
                emit photoChanged();
                activeLens = pendingName.isEmpty() ? std::move(result.name) : pendingName;
                activePath = pendingPath;
                if (!result.path.isEmpty()) {
                    // A Lens fetched from a link is now in the catalog: show it there.
                    activePath = result.path;
                    readCatalog();
                }
                if (!activePath.isEmpty()) {
                    settings.setValue("lastLens", activePath);
                    noteRecent(activePath);
                }
                lookIndex = 0;
                retouchAmount = renderer->retouchIntensity;
                importStatus.clear();
                emit lensChanged();
                emit retouchIntensityChanged();
            } else {
                importStatus = result.error;
            }
            importPending = false;
            pendingPath.clear();
            pendingName.clear();
            emit importChanged();
        });
        discoverEngine = new LensDiscover(this);
        photoNeeded = renderer && renderer->needsPhoto();
        readCatalog();
        // A Lens given on the command line is shown by its catalog name and marked in the browser.
        if (!archive.isEmpty()) {
            activePath = QDir::cleanPath(QFileInfo(archive).absoluteFilePath());
            for (const QVariant &entry : std::as_const(catalog))
                if (entry.toMap().value("path").toString() == activePath)
                    activeLens = entry.toMap().value("name").toString();
        }
        capture.setVideoSink(&input);
        connect(&input, &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame &frame) {
            if (camera)
                present(frame.toImage());
        });
        connect(&devices, &QMediaDevices::videoInputsChanged, this, [this] {
            emit sourcesChanged();
        });
        timer.setInterval(33);
        connect(&timer, &QTimer::timeout, this, [this] {
            QImage image(renderer->frameSize(), QImage::Format_RGBA8888);
            // --still IMAGE: a picture stands in for the camera (for demonstrations and screenshots).
            if (!still.isNull()) {
                if (still.size() != image.size())
                    still = still.scaled(image.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
                                .copy((still.scaled(image.size(), Qt::KeepAspectRatioByExpanding).width() - image.width()) / 2,
                                      (still.scaled(image.size(), Qt::KeepAspectRatioByExpanding).height() - image.height()) / 2, image.width(),
                                      image.height())
                                .convertToFormat(QImage::Format_RGBA8888);
                present(still);
                return;
            }
            image.fill(QColor("#182336"));
            QPainter painter(&image);
            painter.scale(image.width() / 640.0, image.height() / 360.0);
            painter.fillRect(0, 270, 640, 90, QColor("#253750"));
            painter.setBrush(QColor("#ffd60a"));
            painter.setPen(Qt::NoPen);
            painter.drawEllipse((tick++ % 560), 148, 80, 80);
            painter.end();
            present(image);
        });
        connect(&output, &QProcess::stateChanged, this, &CameraController::publishingChanged);
        output.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        connect(&output, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
            setStatus(output.errorString());
        });
        connect(&output, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                this, [this](int code, QProcess::ExitStatus exitStatus) {
            setStatus(code || exitStatus != QProcess::NormalExit
                      ? tr("Virtual camera stopped. Check the device and FFmpeg output.")
                      : tr("Virtual camera stopped."));
        });

        resourceFetch.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        connect(&resourceFetch, &QProcess::readyReadStandardOutput, this, [this] {
            while (resourceFetch.canReadLine()) {
                const ResourceUpdate update = readResourceLine(QString::fromUtf8(resourceFetch.readLine()));
                if (update.kind == ResourceUpdate::None)
                    continue;
                resourceStatus = update.text;
                resourceProgress = update.fraction;
                resourceFailed = update.kind == ResourceUpdate::Error;
                emit resourcesChanged();
            }
        });
        connect(&resourceFetch, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                resourceStatus = tr("Could not start the download: %1").arg(resourceFetch.errorString());
                emit resourcesChanged();
            }
        });
        connect(&resourceFetch, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int code, QProcess::ExitStatus exitStatus) {
            if (exitStatus != QProcess::NormalExit)
                resourceStatus = tr("The download was stopped.");
            else if (code != 0 && !resourceFailed)
                resourceStatus = tr("The download did not finish.");
            // A Lens worn before the files came is put on again, now with them.
            if (lensResourcesReady() && !activePath.isEmpty())
                loadLens(activePath, activeLens);
            emit resourcesChanged();
        });

        const auto state = qEnvironmentVariable("XDG_STATE_HOME", QDir::homePath() + "/.local/state");
        themePath = state + "/omarchy/current/theme/colors.toml";
        connect(&themeRefresh, &QTimer::timeout, this, &CameraController::readTheme);
        // The stage's troubles (a mistake in an effect file, no person mask) reach the window.
        connect(&themeRefresh, &QTimer::timeout, this, [this] {
            const QString problem = stack.isEmpty() ? QString() : effectStage->problem();
            if (problem != effectStatus) {
                effectStatus = problem;
                emit effectStatusChanged();
            }
        });
        userEffects = Paths::userEffects();
        effectStage->setSegmenter(Paths::helperPython("segmentation"), {Paths::toolPath("segment.py"), "--serve"});
        for (const QString &saved : settings.value("effectStack").toStringList()) {
            const QStringList parts = saved.split('|');
            if (parts.size() == 3 && stack.size() < EffectStage::mostLayers)
                stack.append({parts[0], std::clamp(parts[1].toInt(), 0, 2), std::clamp(parts[2].toDouble(), 0.0, 1.0)});
        }
        // From before effects could be stacked: the one effect, its place and its strength.
        if (stack.isEmpty() && !settings.value("effect").toString().isEmpty())
            stack.append({settings.value("effect").toString(), settings.value("effectWhere", 0).toInt(), settings.value("effectAmount", 0.7).toDouble()});
        settings.remove("effect");
        // An editor may replace a file instead of writing into it: a short wait, then read again.
        const auto reread = [this] { QTimer::singleShot(150, this, &CameraController::refreshEffects); };
        connect(&effectWatch, &QFileSystemWatcher::directoryChanged, this, reread);
        connect(&effectWatch, &QFileSystemWatcher::fileChanged, this, reread);
        refreshEffects();
        themeRefresh.start(1000);
        readTheme();
    }

    ~CameraController() override
    {
        renderThread.waitForDone();
        imported.waitForFinished();
#ifdef Q_OS_WIN
        windowsOutput.stop();
#endif
        if (fetchingResources()) {
            // Its finished handler would put a Lens on during destruction.
            disconnect(&resourceFetch, nullptr, this, nullptr);
            resourceFetch.kill();
            resourceFetch.waitForFinished(2000);
        }
        output.closeWriteChannel();
        if (publishing() && !output.waitForFinished(1200)) {
            output.kill();
            output.waitForFinished();
        }
    }

    QStringList sources() const
    {
        QStringList names{tr("Test pattern")};
        for (const auto &device : cameraInputs())
            names.append(device.description());
        return names;
    }

    bool gpuEngine() const { return bool(LensRenderer::engineFactory); }

    bool lensResourcesReady() const
    {
#ifdef SNAPCAM_DLIB
        const bool tracksFaces = true;
#else
        const bool tracksFaces = false;
#endif
        return ::lensResourcesReady(Paths::coreResources(coreResources), Paths::faceModel(faceModel), tracksFaces);
    }
    bool fetchingResources() const { return resourceFetch.state() != QProcess::NotRunning; }
    // Downloads the face model into the user runtime, and Snap's resource files only where the
    // program has no own resources of its own.
    Q_INVOKABLE void fetchLensResources()
    {
        if (fetchingResources())
            return;
        const bool ownResources = QDir(Paths::coreResources(coreResources)).exists("scenarium");
        QStringList arguments{Paths::toolPath("fetch_snap_resources.py"), "--runtime", Paths::userRuntime()};
        if (ownResources)
            arguments << "--no-snap-bundle";
        // The installer ships innoextract beside the program; elsewhere it comes from the system.
        const QString innoextract = QDir(Paths::appDir()).filePath("innoextract.exe");
        if (QFile::exists(innoextract))
            arguments << "--innoextract" << innoextract;
        resourceStatus = ownResources ? tr("Downloading the face model…") : tr("Looking for Snap Camera 1.21.0…");
        resourceProgress = -1;
        resourceFailed = false;
        resourceFetch.start(Paths::systemPython(), arguments);
        emit resourcesChanged();
    }
    Q_INVOKABLE void cancelLensResources()
    {
        if (fetchingResources())
            resourceFetch.kill();
    }
    QString lensPath() const { return activePath; }
    QVariantList lenses() const { return catalog; }

    // Loads a Lens from the browser. `name` is shown instead of the file's name.
    Q_INVOKABLE void loadLens(const QString &path, const QString &name)
    {
        if (importPending)
            return;
        pendingPath = path;
        pendingName = name;
        importLens(QUrl::fromLocalFile(path));
    }

    // A click on the preview at (x, y), each from 0 to 1 within the picture, y
    // from the top: a tap for the Lens's scripts.
    QVariantList effectList() const
    {
        QVariantList list;
        for (const EffectInfo &effect : knownEffects)
            list.append(QVariantMap{{"id", effect.id}, {"name", effect.name}, {"custom", effect.custom}});
        return list;
    }
    int mostEffects() const { return EffectStage::mostLayers; }
    const EffectInfo *knownEffect(const QString &id) const
    {
        for (const EffectInfo &effect : knownEffects)
            if (effect.id == id)
                return &effect;
        return nullptr;
    }
    QVariantList effectLayers() const
    {
        QVariantList list;
        for (const StackedEffect &layer : stack)
            if (const EffectInfo *effect = knownEffect(layer.id))
                list.append(QVariantMap{{"id", layer.id}, {"name", effect->name}, {"where", layer.where}, {"amount", layer.amount}});
        return list;
    }
    QString effectName() const
    {
        QStringList names;
        for (const StackedEffect &layer : stack)
            if (const EffectInfo *effect = knownEffect(layer.id))
                names.append(effect->name);
        return names.join(QStringLiteral(" + "));
    }
    // Hands the stack to the stage and keeps it for the next session.
    void applyEffects()
    {
        QList<EffectStage::Layer> layers;
        QStringList saved;
        for (const StackedEffect &layer : std::as_const(stack)) {
            saved.append(QStringLiteral("%1|%2|%3").arg(layer.id).arg(layer.where).arg(layer.amount));
            const EffectInfo *effect = knownEffect(layer.id);
            QFile file(effect ? effect->path : QString());
            if (effect && file.open(QIODevice::ReadOnly))
                layers.append({QString::fromUtf8(file.readAll()), layer.where, float(layer.amount)});
        }
        settings.setValue("effectStack", saved);
        effectStage->setLayers(layers);
        emit effectChanged();
    }
    // Puts an effect on top of the ones in use, or takes it off if it is on.
    Q_INVOKABLE void toggleEffect(const QString &id)
    {
        const auto at = std::find_if(stack.begin(), stack.end(), [&](const StackedEffect &layer) { return layer.id == id; });
        if (at != stack.end())
            stack.erase(at);
        else if (knownEffect(id) && stack.size() < EffectStage::mostLayers)
            stack.append({id, 0, 0.7});
        applyEffects();
    }
    Q_INVOKABLE void setEffectWhere(const QString &id, int where)
    {
        for (StackedEffect &layer : stack)
            if (layer.id == id)
                layer.where = std::clamp(where, 0, 2);
        applyEffects();
    }
    Q_INVOKABLE void setEffectAmount(const QString &id, double amount)
    {
        for (StackedEffect &layer : stack)
            if (layer.id == id)
                layer.amount = std::clamp(amount, 0.0, 1.0);
        applyEffects();
    }
    Q_INVOKABLE void clearEffects()
    {
        stack.clear();
        applyEffects();
    }
    // Opens the folder of the user's own effects, with a first one to change if it is empty.
    Q_INVOKABLE void openEffectsFolder()
    {
        QDir folder(userEffects);
        folder.mkpath(".");
        if (folder.entryList({"*.glsl"}, QDir::Files).isEmpty()) {
            QFile::copy(":/effects/README.txt", folder.filePath("README.txt"));
            QFile::copy(":/effects/channel-drift.glsl", folder.filePath("my-first-effect.glsl"));
            for (const char *name : {"README.txt", "my-first-effect.glsl"})
                QFile::setPermissions(folder.filePath(name), QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
        }
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder.absolutePath()));
        refreshEffects();
    }
    // Reads the effect folders again; a changed file in use is drawn at once.
    void refreshEffects()
    {
        knownEffects = EffectStage::list(":/effects", userEffects);
        if (QDir(userEffects).exists() && !effectWatch.directories().contains(userEffects))
            effectWatch.addPath(userEffects);
        for (const EffectInfo &effect : std::as_const(knownEffects))
            if (effect.custom && !effectWatch.files().contains(effect.path))
                effectWatch.addPath(effect.path);
        emit effectsChanged();
        applyEffects();
    }

    Q_INVOKABLE void tapLens(double x, double y)
    {
        effectStage->reseed();
        if (x >= 0 && x <= 1 && y >= 0 && y <= 1)
            renderer->tap(QPointF(x, y));
    }

    // A drag on the picture: phase 0 starts, 1 moves, 2 ends. A Lens's scripts
    // receive the touch events and the interaction components their handlers.
    Q_INVOKABLE void touchLens(double x, double y, int phase)
    {
        effectStage->reseed();
        if (x >= 0 && x <= 1 && y >= 0 && y <= 1 && phase >= 0 && phase <= 2)
            renderer->touch(QPointF(x, y), phase);
    }

    // The Lens's sounds: an AudioComponent's track is written once to the cache
    // and played from there; stop, pause, resume and volume follow the scripts.
    void playSounds()
    {
        if (!renderer)
            return;
        const QList<LensSound> sounds = renderer->takeSounds();
        for (const LensSound &sound : sounds) {
            QMediaPlayer *player = soundPlayers.value(sound.component);
            if (sound.action == "play") {
                if (!player) {
                    player = new QMediaPlayer(this);
                    auto *output = new QAudioOutput(this);
                    player->setAudioOutput(output);
                    soundPlayers.insert(sound.component, player);
                    soundOutputs.insert(sound.component, output);
                }
                if (!sound.data.isEmpty()) {
                    const QString file = cacheSound(sound);
                    if (!file.isEmpty() && player->source() != QUrl::fromLocalFile(file))
                        player->setSource(QUrl::fromLocalFile(file));
                }
                if (QAudioOutput *output = soundOutputs.value(sound.component))
                    output->setVolume(qBound(0.0f, sound.volume, 1.0f));
                player->setLoops(sound.loop ? QMediaPlayer::Infinite : 1);
                player->play();
            } else if (sound.action == "stop") {
                if (player)
                    player->stop();
            } else if (sound.action == "pause") {
                if (player)
                    player->pause();
            } else if (sound.action == "resume") {
                if (player)
                    player->play();
            } else if (sound.action == "volume") {
                if (QAudioOutput *output = soundOutputs.value(sound.component))
                    output->setVolume(qBound(0.0f, sound.volume, 1.0f));
            }
        }
    }
    // The bytes of a sound, in a file the player can read; empty if it cannot be written.
    QString cacheSound(const LensSound &sound)
    {
        const QString folder = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/lens-audio";
        QDir().mkpath(folder);
        const QByteArray hash = QCryptographicHash::hash(sound.data, QCryptographicHash::Sha1).toHex();
        const QString suffix = QFileInfo(sound.path).suffix();
        const QString file = QDir(folder).filePath(QString::fromLatin1(hash) + (suffix.isEmpty() ? QString() : "." + suffix));
        if (QFile::exists(file))
            return file;
        QSaveFile out(file);
        if (!out.open(QIODevice::WriteOnly) || out.write(sound.data) != sound.data.size() || !out.commit())
            return QString();
        return file;
    }
    void stopSounds()
    {
        for (QMediaPlayer *player : std::as_const(soundPlayers))
            player->stop();
    }
    void clearSounds()
    {
        stopSounds();
        qDeleteAll(soundPlayers);
        soundPlayers.clear();
        qDeleteAll(soundOutputs);
        soundOutputs.clear();
    }

    // A picture picker's request: the window opens its file dialog for this texture.
    void showPhotos()
    {
        if (!renderer)
            return;
        const QList<LensPhotoRequest> requests = renderer->takePhotos();
        for (const LensPhotoRequest &request : requests) {
            if (request.action == "show") {
                photoTexture = request.texture;
                photoNeeded = true;
                emit photoRequested();
            } else if (request.action == "hide" && request.texture == photoTexture) {
                photoTexture.clear();
            }
        }
    }
    // The client's hint captions: the Lens's HintsComponent asks for an id; the
    // window shows the text until hideHint or the duration runs out.
    void showHints()
    {
        if (!renderer)
            return;
        const QList<LensHint> hints = renderer->takeHints();
        for (const LensHint &hint : hints) {
            if (hint.action == "hide") {
                if (hint.id.isEmpty() || hint.id == currentHint) {
                    currentHint.clear();
                    hintTimer.stop();
                    hintShown = false;
                    emit hintChanged();
                }
                continue;
            }
            if (hint.action != "show" || hint.id.isEmpty())
                continue;
            if (qEnvironmentVariableIsSet("SNAPCAM_DEBUG_HINTS"))
                fprintf(stderr, "app hint: %s -> %s\n", qPrintable(hint.id), qPrintable(hintText(hint.id)));
            currentHint = hint.id;
            shownHint = hintText(hint.id);
            hintShown = !shownHint.isEmpty();
            if (hint.seconds > 0)
                hintTimer.start(int(qBound(0.5, hint.seconds, 30.0) * 1000));
            else
                hintTimer.stop();
            emit hintChanged();
        }
    }
    static QString hintText(const QString &id)
    {
        static const QHash<QString, QString> known{
            {"lens_hint_open_your_mouth", "OPEN YOUR MOUTH"},
            {"lens_hint_raise_your_eyebrows", "RAISE YOUR EYEBROWS"},
            {"lens_hint_raise_your_eyebrows_again", "RAISE YOUR EYEBROWS AGAIN"},
            {"lens_hint_now_raise_your_eyebrows", "NOW RAISE YOUR EYEBROWS"},
            {"lens_hint_keep_raising_your_eyebrows", "KEEP RAISING YOUR EYEBROWS"},
            {"lens_hint_raise_eyebrows_or_open_mouth", "RAISE YOUR EYEBROWS OR OPEN YOUR MOUTH"},
            {"lens_hint_raise_your_eyebrows_to_start_the_game", "RAISE YOUR EYEBROWS TO START"},
            {"lens_hint_open_your_mouth_again", "OPEN YOUR MOUTH AGAIN"},
            {"lens_hint_now_open_your_mouth", "NOW OPEN YOUR MOUTH"},
            {"lens_hint_tap", "TAP"}, {"lens_hint_kiss", "KISS"}, {"lens_hint_kiss_again", "KISS AGAIN"},
            {"lens_hint_now_kiss", "NOW KISS"}, {"lens_hint_blow_a_kiss", "BLOW A KISS"},
            {"lens_hint_blow_a_kiss_voice_chang", "BLOW A KISS"}, {"lens_hint_smile", "SMILE"},
            {"lens_hint_smile_again", "SMILE AGAIN"}, {"lens_hint_now_smile", "NOW SMILE"},
            {"lens_hint_do_not_smile", "DON'T SMILE"}, {"lens_hint_blink", "BLINK"},
            {"lens_hint_find_face", "FIND A FACE"}, {"lens_hint_draw_with_your_finger", "DRAW WITH YOUR FINGER"},
            {"lens_hint_look_up", "LOOK UP"}, {"lens_hint_look_around", "LOOK AROUND"},
            {"lens_hint_swap_camera", "SWAP CAMERA"}, {"lens_hint_try_rear_camera", "TRY THE REAR CAMERA"},
            {"lens_hint_try_friend", "TRY WITH A FRIEND"}, {"lens_hint_do_not_try_with_a_friend", "DON'T TRY WITH A FRIEND"},
            {"lens_hint_make_some_noise", "MAKE SOME NOISE"}, {"lens_hint_voice_changer", "TRY THE VOICE CHANGER"},
            {"lens_hint_face_swap", "SWAP FACES"}, {"lens_hint_face_swap_camera_roll", "PICK A PHOTO"},
        };
        if (known.contains(id))
            return known.value(id);
        QString text = id;
        if (text.startsWith("lens_hint_"))
            text.remove(0, 10);
        text.replace('_', ' ');
        return text.toUpper();
    }
    QString lensHint() const { return hintShown ? shownHint : QString(); }
    bool lensHintVisible() const { return hintShown; }
    bool lensNeedsPhoto() const { return photoNeeded; }
    bool lensPhotoPicked() const { return photoPicked; }
    // A picture the user chose for a Lens that takes one (ImagePickerTextureProvider).
    Q_INVOKABLE void chooseLensPhoto(const QUrl &url)
    {
        if (!renderer)
            return;
        const QImage image(url.toLocalFile());
        if (image.isNull()) {
            importStatus = tr("Could not read that picture.");
            emit importChanged();
            return;
        }
        if (photoTexture.isEmpty())
            renderer->setPickedImage(QString(), image);
        else {
            renderer->setPickedImage(photoTexture, image);
            renderer->imagePicked(photoTexture);
        }
        photoPicked = true;
        photoNeeded = true;
        emit photoChanged();
    }

    // Puts the Lens of the last session back on, when none was asked for.
    Q_INVOKABLE void restoreLastLens()
    {
        const QString path = settings.value("lastLens").toString();
        if (!activePath.isEmpty() || !activeLens.isEmpty() || path.isEmpty())
            return;
        for (const QVariant &entry : std::as_const(catalog))
            if (entry.toMap().value("path").toString() == path)
                loadLens(path, entry.toMap().value("name").toString());
    }

    Q_INVOKABLE void clearLens()
    {
        if (importPending)
            return;
        stopSounds();
        ++sourceGeneration;
        if (renderer)
            renderer->setPickedImage(QString(), QImage());
        photoNeeded = false;
        photoPicked = false;
        photoTexture.clear();
        emit photoChanged();
        renderer = std::make_shared<LensRenderer>(renderer->frameSize());
        activeLens.clear();
        activePath.clear();
        lookIndex = 0;
        importStatus.clear();
        settings.remove("lastLens");
        emit lensChanged();
        emit importChanged();
    }

    Q_INVOKABLE void toggleFavorite(const QString &id)
    {
        QStringList favorites = settings.value("favorites").toStringList();
        if (!favorites.removeOne(id))
            favorites.append(id);
        settings.setValue("favorites", favorites);
        // The catalog list itself stays as it is, so that the browser keeps its place.
        emit marksChanged();
    }
    // Takes a Lens out of the library, and off the picture when it is the one on.
    Q_INVOKABLE bool removeLens(const QString &id)
    {
        if (importPending)
            return false;
        QString path;
        for (const QVariant &entry : std::as_const(catalog))
            if (entry.toMap().value("id").toString() == id)
                path = entry.toMap().value("path").toString();
        QString error;
        if (!removeFromLensCatalog(id, QDir(Paths::userRuntime() + "/ravenous-catalog"), error)) {
            importStatus = error;
            emit importChanged();
            return false;
        }
        if (!path.isEmpty() && QDir::cleanPath(path) == QDir::cleanPath(activePath))
            clearLens();
        QStringList favorites = settings.value("favorites").toStringList();
        if (favorites.removeOne(id))
            settings.setValue("favorites", favorites);
        QStringList recent = settings.value("recent").toStringList();
        if (recent.removeOne(id))
            settings.setValue("recent", recent);
        readCatalog();
        emit marksChanged();
        importStatus = tr("Removed the Lens from the library.");
        emit importChanged();
        return true;
    }

    QStringList favoriteIds() const { return settings.value("favorites").toStringList(); }
    QStringList recentIds() const { return settings.value("recent").toStringList(); }
    QString lensCreator() const
    {
        for (const QVariant &entry : std::as_const(catalog))
            if (entry.toMap().value("path").toString() == activePath)
                return entry.toMap().value("creator").toString();
        return {};
    }

    bool hasColorLut() const { return renderer->hasColorLut(); }
    QString faceStatus() const { return renderer->faceStatus; }
    QString lensName() const { return activeLens; }
    QString lensLook() const { return renderer->lookNames().value(lookIndex); }
    Q_INVOKABLE void nextLensLook()
    {
        const int count = renderer->lookNames().size();
        if (count > 1) {
            lookIndex = (lookIndex + 1) % count;
            emit lensChanged();
        }
    }
    bool importing() const { return importPending; }
    double colorIntensity() const { return gradeAmount; }
    void setColorIntensity(double value) { gradeAmount = value; }
    double retouchIntensity() const { return retouchAmount; }
    void setRetouchIntensity(double value)
    {
        retouchAmount = value;
        emit retouchIntensityChanged();
    }

#ifdef Q_OS_WIN
    bool publishing() const { return windowsOutput.running(); }
    bool windowsCamera() const { return true; }
#else
    bool publishing() const { return output.state() != QProcess::NotRunning; }
    bool windowsCamera() const { return false; }
#endif

    Q_INVOKABLE void attach(QVideoSink *sink) { preview = sink; }

    LensDiscover *discover() const { return discoverEngine; }

    // Imports a Lens shown by the Discover page: Jaku's listing names it, and
    // the archive's unlock endpoint gives the package.
    Q_INVOKABLE void importJakuLens(const QVariantMap &lens)
    {
        if (importPending)
            return;
        const QString id = lens.value("id").toString();
        if (id.isEmpty()) {
            importStatus = tr("That Lens has no id.");
            emit importChanged();
            return;
        }
        importPending = true;
        importStatus = tr("Importing %1…").arg(lens.value("name").toString());
        emit importChanged();
        const QJsonObject listing = QJsonObject::fromVariantMap(lens);
        imported.setFuture(QtConcurrent::run(
            [listing, size = renderer->frameSize(), faceModel = faceModel, coreResources = coreResources] {
                LensImport result;
                const auto added = importJakuIntoLensCatalog(listing, QDir(Paths::userRuntime() + "/ravenous-catalog"));
                if (!added.success) {
                    result.error = added.message;
                    return result;
                }
                describeCatalogLens(QDir(Paths::installRoot()), added.id);
                result.name = added.name;
                result.path = added.path;
                auto candidate = std::make_shared<LensRenderer>(size);
                if (!candidate->loadArchive(added.path, result.error, faceModel, coreResources)) {
                    result.error = QObject::tr("Imported %1, but SnapKam could not load it. %2").arg(added.name, result.error);
                    return result;
                }
                result.renderer = candidate;
                return result;
            }));
    }

    Q_INVOKABLE void importLens(const QUrl &url)
    {
        if (importPending)
            return;
        const auto page = url.isLocalFile() ? QUrl() : snapchatLensPage(url);
        if (!url.isLocalFile() && page.isEmpty()) {
            importStatus = tr("Choose a local Lens archive or enter a Snapchat Lens share link.");
            emit importChanged();
            return;
        }
        importPending = true;
        importStatus = tr("Importing Lens…");
        emit importChanged();
        imported.setFuture(QtConcurrent::run(
            [url, page, size = renderer->frameSize(),
             faceModel = faceModel, coreResources = coreResources, colorMask = colorMask] {
                LensImport result;
                auto path = url.toLocalFile();
                if (!page.isEmpty()) {
                    // A Lens from a link goes into the catalog, with its kinds and preview
                    // picture, so that it is there the next time too.
                    const auto added = importIntoLensCatalog(url.toString(), QDir(Paths::userRuntime() + "/ravenous-catalog"));
                    if (!added.success) {
                        result.error = added.message;
                        return result;
                    }
                    describeCatalogLens(QDir(Paths::installRoot()), added.id);
                    result.name = added.name;
                    result.path = path = added.path;
                } else {
                    result.name = QFileInfo(path).fileName();
                }
                auto candidate = std::make_shared<LensRenderer>(size);
                if (!candidate->loadArchive(path, result.error, faceModel, coreResources)) {
                    if (!page.isEmpty())
                        result.error = QObject::tr("Downloaded %1, but Snapcam could not load it. %2")
                                           .arg(result.name, result.error);
                    return result;
                }
                if (!colorMask.isEmpty() && !candidate->loadColorMask(colorMask)) {
                    result.error = QObject::tr("Could not apply the configured color mask to this Lens.");
                    return result;
                }
                result.renderer = std::move(candidate);
                return result;
            }));
    }

    Q_INVOKABLE void selectSource(int index)
    {
        ++sourceGeneration;
        pendingFrame = {};
        resetPending = true;
        timer.stop();
        capture.setCamera(nullptr);
        delete camera;
        camera = nullptr;
        if (preview)
            preview->setVideoFrame({});
        const auto inputs = cameraInputs();
        if (index == 0) {
            timer.start();
            setStatus(tr("Test pattern active"));
        } else if (index > 0 && index <= inputs.size()) {
            const auto device = inputs.at(index - 1);
            camera = new QCamera(device, this);
            // Prefer 30 fps among modes that can fill the output, then minimize decode size.
            const auto size = renderer->frameSize();
            QCameraFormat preferred;
            std::pair<bool, qint64> preferredRank;
            for (const auto &format : device.videoFormats()) {
                const auto resolution = format.resolution();
                if (resolution.width() < size.width() || resolution.height() < size.height())
                    continue;
                const auto rank = std::pair { format.maxFrameRate() < 29.97,
                    qint64(resolution.width()) * resolution.height() };
                if (preferred.isNull() || rank < preferredRank) {
                    preferred = format;
                    preferredRank = rank;
                }
            }
            if (!preferred.isNull())
                camera->setCameraFormat(preferred);
            connect(camera, &QCamera::errorOccurred, this, [this](QCamera::Error, const QString &message) {
                qWarning().noquote() << message;
                setStatus(message);
            });
            capture.setCamera(camera);
            setStatus(tr("Opening %1").arg(device.description()));
            connect(camera, &QCamera::activeChanged, this, [this](bool active) {
                if (active)
                    setStatus(tr("Camera active"));
            });
            camera->start();
        } else {
            setStatus(tr("Select a camera source."));
        }
    }

    // Every camera the system offers. Loopback devices stay in the list: one may
    // be another program's virtual camera (OBS's, for one), which is a fair source.
    static QList<QCameraDevice> cameraInputs() { return QMediaDevices::videoInputs(); }

    // Other programs that have `path` open, by name: a loopback device takes one writer.
    static QStringList deviceUsers(const QString &path)
    {
        QStringList users;
        const QDir proc("/proc");
        for (const QString &entry : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            bool numeric = false;
            const qint64 pid = entry.toLongLong(&numeric);
            if (!numeric || pid == QCoreApplication::applicationPid())
                continue;
            const QDir descriptors(proc.filePath(entry + "/fd"));
            for (const QFileInfo &link : descriptors.entryInfoList(QDir::Files | QDir::System | QDir::NoDotAndDotDot)) {
                if (link.symLinkTarget() != path)
                    continue;
                QFile comm(proc.filePath(entry + "/comm"));
                const QString name = comm.open(QIODevice::ReadOnly) ? QString::fromUtf8(comm.readAll()).trimmed() : entry;
                if (!users.contains(name))
                    users.append(name);
                break;
            }
        }
        return users;
    }

    // Loopback devices are the video devices that belong to no hardware: the
    // kernel lists them under /sys/devices/virtual/video4linux.
    static QList<QPair<QString, QString>> loopbackDevices()
    {
        QList<QPair<QString, QString>> found;
        const QDir virtualDevices("/sys/devices/virtual/video4linux");
        for (const QString &entry : virtualDevices.entryList({"video*"}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            QFile nameFile(virtualDevices.filePath(entry + "/name"));
            const QString name = nameFile.open(QIODevice::ReadOnly) ? QString::fromUtf8(nameFile.readAll()).trimmed() : QString();
            if (QFile::exists("/dev/" + entry))
                found.append({"/dev/" + entry, name.isEmpty() ? entry : name});
        }
        return found;
    }
#ifdef Q_OS_WIN
    // One camera, the installer's, when it is there.
    QStringList outputDevices() const { return windowsOutput.installed() ? QStringList{"SnapKam"} : QStringList(); }
    QStringList outputDeviceNames() const { return outputDevices(); }
    QString outputDevice() const { return outputDevices().value(0); }
    Q_INVOKABLE QString createDeviceCommand() const { return {}; }
    void setOutputDevice(const QString &) {}

    Q_INVOKABLE void toggleOutput(const QString & = {})
    {
        if (publishing()) {
            windowsOutput.stop();
            setStatus(tr("Virtual camera stopped."));
            emit publishingChanged();
            return;
        }
        QString error;
        if (!windowsOutput.start(renderer->frameSize(), error))
            setStatus(error);
        else
            setStatus(tr("Sending video to the SnapKam camera"));
        emit publishingChanged(); // on failure, puts the switch back
    }
#else
    QStringList outputDevices() const
    {
        QStringList paths;
        for (const auto &device : loopbackDevices())
            paths.append(device.first);
        return paths;
    }
    QStringList outputDeviceNames() const
    {
        QStringList names;
        for (const auto &device : loopbackDevices())
            names.append(QStringLiteral("%1 (%2)").arg(device.second, device.first));
        return names;
    }
    // The chosen device while it exists. Otherwise the first that no other
    // program has open, and failing that the first one found.
    QString outputDevice() const
    {
        const QStringList paths = outputDevices();
        const QString chosen = settings.value("outputDevice").toString();
        if (paths.contains(chosen))
            return chosen;
        for (const QString &path : paths)
            if (deviceUsers(path).isEmpty())
                return path;
        return paths.value(0);
    }
    // The command that makes a loopback device for this app.
    Q_INVOKABLE QString createDeviceCommand() const
    {
        return QStringLiteral("sudo modprobe v4l2loopback\nsudo v4l2loopback-ctl add -n 'SnapKam' -x 1");
    }
    void setOutputDevice(const QString &path)
    {
        settings.setValue("outputDevice", path);
        emit outputDevicesChanged();
    }

    // With an empty `path` the chosen loopback device is used.
    Q_INVOKABLE void toggleOutput(const QString &requested = {})
    {
        if (publishing()) {
            output.closeWriteChannel();
            return;
        }
        emit outputDevicesChanged(); // devices may have come or gone since the window opened
        const QString path = requested.isEmpty() ? outputDevice() : requested;
        if (path.isEmpty()) {
            setStatus(tr("No virtual camera device found. Create one with: sudo modprobe v4l2loopback, then "
                         "sudo v4l2loopback-ctl add -n 'SnapKam' -x 1"));
            emit publishingChanged(); // puts the switch back
            return;
        }
        if (!QRegularExpression("^/dev/video[0-9]+$").match(path).hasMatch()) {
            setStatus(tr("Enter a V4L2 loopback device such as /dev/video10."));
            emit publishingChanged();
            return;
        }
        const int fd = open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        v4l2_capability caps{};
        const bool queried = fd >= 0 && ioctl(fd, VIDIOC_QUERYCAP, &caps) == 0;
        if (fd >= 0)
            close(fd);
        const quint32 flags = caps.capabilities & V4L2_CAP_DEVICE_CAPS
                             ? caps.device_caps : caps.capabilities;
        if (!queried || QByteArray(reinterpret_cast<const char *>(caps.driver), sizeof caps.driver)
                            .split('\0').first() != "v4l2 loopback"
            || !(flags & V4L2_CAP_VIDEO_OUTPUT)) {
            setStatus(tr("%1 is not an available V4L2 loopback output.").arg(path));
            emit publishingChanged();
            return;
        }
        const QStringList users = deviceUsers(path);
        if (!users.isEmpty()) {
            setStatus(tr("%1 is in use by %2. The virtual camera needs a loopback device of its own: see Output device in the menu.")
                          .arg(path, users.join(", ")));
            emit publishingChanged();
            return;
        }
        const auto size = renderer->frameSize();
        const auto videoSize = QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
        output.start("ffmpeg", {"-nostdin", "-hide_banner", "-loglevel", "error",
                                "-f", "rawvideo", "-pixel_format", "rgba",
                                "-video_size", videoSize, "-framerate", "30", "-i", "pipe:0",
                                "-pix_fmt", "yuyv422", "-f", "v4l2", path});
        setStatus(tr("Sending video to %1").arg(path));
    }
#endif

signals:
    void sourcesChanged();
    void statusChanged();
    void publishingChanged();
    void accentChanged();
    void effectsChanged();
    void effectChanged();
    void effectStatusChanged();
    void retouchIntensityChanged();
    void lensChanged();
    void hintChanged();
    void photoChanged();
    void photoRequested();
    void importChanged();
    void lensesChanged();
    void marksChanged();
    void outputDevicesChanged();
    void resourcesChanged();

private:
    void setStatus(const QString &value)
    {
        status = value;
        emit statusChanged();
    }

    // Puts the Lens at `path` at the front of the recently used ones (eighteen are kept).
    void noteRecent(const QString &path)
    {
        for (const QVariant &entry : std::as_const(catalog)) {
            if (entry.toMap().value("path").toString() != path)
                continue;
            const QString id = entry.toMap().value("id").toString();
            QStringList recent = settings.value("recent").toStringList();
            recent.removeAll(id);
            recent.prepend(id);
            settings.setValue("recent", recent.mid(0, 18));
            emit marksChanged();
            return;
        }
    }

    // Reads the local Lens catalog for the browser: names from catalog.json,
    // archives beside it, pictures from runtime/lens-thumbnails (tools/lens_thumbnails.py).
    void readCatalog()
    {
        const QDir runtime(Paths::userRuntime());
        const QDir library(runtime.filePath("ravenous-catalog"));
        QFile file(library.filePath("catalog.json"));
        catalog.clear();
        if (file.open(QIODevice::ReadOnly) && file.size() < 64 * 1024 * 1024) {
            const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
            const QJsonObject unlocks = root.value("unlocks").toObject();
            QJsonObject kinds;
            QFile tags(runtime.filePath("lens-tags.json"));
            if (tags.open(QIODevice::ReadOnly) && tags.size() < 16 * 1024 * 1024)
                kinds = QJsonDocument::fromJson(tags.readAll()).object();
            for (const auto &entry : root.value("lenses").toArray()) {
                const QJsonObject lens = entry.toObject();
                const QString id = lens.value("unlockable_id").toVariant().toString();
                const QString asset = unlocks.value(id).toObject().value("asset").toString();
                const QString path = QDir::cleanPath(library.filePath("assets/" + asset));
                // Asset names come from the catalog: keep them inside the assets folder.
                if (id.isEmpty() || asset.isEmpty() || asset.contains('/') || !QFile::exists(path))
                    continue;
                catalog.append(QVariantMap{
                    {"id", id},
                    {"name", lens.value("lens_name").toString(id)},
                    {"creator", lens.value("user_display_name").toString()},
                    {"path", path},
                    {"thumbnail", QUrl::fromLocalFile(QDir::cleanPath(runtime.filePath("lens-thumbnails/" + id + ".jpg"))).toString()},
                    {"tags", kinds.value(id).toObject().value("tags").toVariant().toStringList()},
                    // A Lens nothing is known about counts as complete.
                    {"complete", kinds.value(id).toObject().value("complete").toBool(true)},
                });
            }
        }
        emit lensesChanged();
    }

    void readTheme()
    {
        QFile file(themePath);
        const QString text = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        const auto named = [&](const char *key, const char *fallback) {
            const auto match = QRegularExpression(QStringLiteral("^\\s*%1\\s*=\\s*\"(#[0-9a-fA-F]{6})\"").arg(QLatin1String(key)),
                                                   QRegularExpression::MultilineOption).match(text);
            return match.hasMatch() ? match.captured(1) : QString::fromLatin1(fallback);
        };
        const QString color = named("accent", "#FFD60A"), back = named("background", "#0e1012"), fore = named("foreground", "#e6e9ec");
        if (accent != color || ground != back || tint != fore) {
            accent = color;
            ground = back;
            tint = fore;
            emit accentChanged();
        }
    }

    void present(const QImage &image)
    {
        if (image.isNull())
            return;
        // Keep only the newest camera frame while the CPU renderer is busy.
        pendingFrame = image;
        pendingTime = animationClock.elapsed() / 1000.0;
        if (!rendering)
            startRender();
    }

    void startRender()
    {
        rendering = true;
        activeGeneration = sourceGeneration;
        rendered.setFuture(QtConcurrent::run(&renderThread,
            [renderer = renderer, image = std::exchange(pendingFrame, {}), time = pendingTime,
             reset = std::exchange(resetPending, false), grade = gradeAmount, retouch = retouchAmount,
             look = lookIndex, stage = effectStage] {
                if (reset)
                    renderer->resetTracking();
                renderer->colorIntensity = grade;
                renderer->retouchIntensity = retouch;
                return stage->apply(image, renderer->render(image, time, look), time);
            }));
    }

    void publishFrame(const QImage &frame)
    {
        if (preview) {
            // The window shows the Lens's own preview target when it draws one (the
            // dock, labels and hints), while the virtual camera keeps the output frame.
            const QImage shown = renderer ? renderer->previewFrame() : QImage();
            preview->setVideoFrame(QVideoFrame(shown.isNull() ? frame : shown));
        }
#ifdef Q_OS_WIN
        windowsOutput.send(frame);
#else
        // Keep at most one frame queued so a slow consumer cannot build latency.
        if (output.state() == QProcess::Running && output.bytesToWrite() == 0)
            output.write(reinterpret_cast<const char *>(frame.constBits()), frame.sizeInBytes());
#endif
    }

    QMediaDevices devices;
    QMediaCaptureSession capture;
    QVideoSink input;
    QPointer<QVideoSink> preview;
    QCamera *camera = nullptr;
    QProcess output;
    QProcess resourceFetch;
    QString resourceStatus;
    double resourceProgress = -1;
    bool resourceFailed = false;
#ifdef Q_OS_WIN
    WindowsCamera windowsOutput;
#endif
    QTimer timer;
    QTimer themeRefresh;
    unsigned tick = 0;
    QString status;
    QString themePath;
    QString accent, ground = "#0e1012", tint = "#e6e9ec";
    std::shared_ptr<EffectStage> effectStage = std::make_shared<EffectStage>();
    QList<EffectInfo> knownEffects;
    struct StackedEffect {
        QString id;
        int where = 0;
        double amount = 0.7;
    };
    QList<StackedEffect> stack;
    QString effectStatus, userEffects;
    QFileSystemWatcher effectWatch;
    std::shared_ptr<LensRenderer> renderer;
    LensDiscover *discoverEngine = nullptr;
    QHash<QString, QMediaPlayer *> soundPlayers;
    QHash<QString, QAudioOutput *> soundOutputs;
    QString currentHint, shownHint;
    bool hintShown = false;
    bool photoNeeded = false, photoPicked = false;
    QString photoTexture;
    QTimer hintTimer;
    QString activeLens, importStatus;
    QString activePath, pendingPath, pendingName;
    QVariantList catalog;
    mutable QSettings settings{"snapkam", "snapkam"};
    int lookIndex = 0;
    QString faceModel, coreResources, colorMask;
    double gradeAmount, retouchAmount;
    QElapsedTimer animationClock;
    QThreadPool renderThread;
    QFutureWatcher<QImage> rendered;
    QFutureWatcher<LensImport> imported;
    QImage pendingFrame;
    double pendingTime = 0;
    quint64 sourceGeneration = 0, activeGeneration = 0;
    bool rendering = false, resetPending = true;
    bool importPending = false;
};

// A Lens may carry its own neutral face mesh. Extract it once, keyed by content,
// so the engine can use the photo's personalised shape.
static QString lensFaceMemberPath(const QString &archivePath, const char *member, const char *prefix)
{
    if (archivePath.isEmpty())
        return {};
    QFile file(archivePath);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024)
        return {};
    const QByteArray archive = file.readAll();
    const QByteArray data = archiveMember(archive, member, 8 * 1024 * 1024);
    if (data.isEmpty())
        return {};
    const QByteArray digest = QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex();
    const QString path = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                             .filePath(QStringLiteral("%1-%2.obj").arg(QString::fromLatin1(prefix),
                                                                       QString::fromLatin1(digest)));
    if (!QFile::exists(path)) {
        QFile output(path);
        if (!output.open(QIODevice::WriteOnly) || output.write(data) != data.size())
            return {};
    }
    return path;
}

static QString lensFaceMeshPath(const QString &archivePath)
{
    return lensFaceMemberPath(archivePath, "FaceMesh/face_mesh_uv.obj", "snapkam-face");
}

static QString lensFacePatchesPath(const QString &archivePath)
{
    return lensFaceMemberPath(archivePath, "FaceMesh/face_mesh_patches.obj", "snapkam-face-patches");
}

// The GPU Lens engine for the live preview and virtual camera (--gpu-engine).
class GpuLiveEngine : public LensEngine {
public:
    bool load(const QString &archivePath, const QString &faceModel, const QString &coreResources, QString &error)
    {
        QFile file(archivePath);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024) {
            error = QObject::tr("Expected a readable Lens archive up to 16 MiB.");
            return false;
        }
        GpuLensOptions options;
        options.coreResources = Paths::coreResources(coreResources);
        options.faceMeshPath = lensFaceMeshPath(archivePath);
        options.facePatchesPath = lensFacePatchesPath(archivePath);
        fprintf(stderr, "Resources: %s\n", qPrintable(QDir::cleanPath(options.coreResources)));
        options.faceModel = Paths::faceModel(faceModel);
        if (!QFile::exists(options.faceModel)) {
            options.faceModel.clear();
            note = QObject::tr("Face effects require a 68-landmark model.");
        }
        options.trackingWidth = 640;
        options.runScripts = true;
        // A script that hangs costs one stalled frame; then the Lens goes on without scripts.
        options.scriptTimeoutMs = 1500;
        // The helper answers in about 2 ms, so the mask is normally the frame's own.
        options.liveBodyMask = [this] { return segmenter.started() ? segmenter.collect(awaitedMask, 12) : QImage(); };
        // The hair model is slower (some 65 ms): the newest mask there is is used, without waiting for this frame's.
        options.liveHairMask = [this] { return hairMasker.started() ? hairMasker.collect(awaitedHair, 0) : QImage(); };
        // A Lens's own bald-head model takes some 30 ms: its newest answer is used, like the hair mask.
        options.modelsMayLag = true;
        // The face mesh model follows turned heads; without its setup the dlib predictor is used.
        const QString landmarkPython = Paths::helperPython("face-landmarks");
        const QString landmarkTool = Paths::toolPath("face_landmarks.py");
        const QString bodyPython = Paths::helperPython("pose-landmarks");
        const QString bodyTool = Paths::toolPath("pose_landmarks.py");
        if (QFile::exists(bodyPython) && QFile::exists(bodyTool)) {
            options.bodyProgram = bodyPython;
            options.bodyArguments = {bodyTool};
            options.bodyWaitMs = 20000;
        }
        if (!options.faceModel.isEmpty() && QFile::exists(landmarkPython) && QFile::exists(landmarkTool) &&
            !qEnvironmentVariableIsSet("SNAPCAM_NO_FACE_MESH")) {
            options.landmarkProgram = landmarkPython;
            options.landmarkArguments = {landmarkTool, "--serve"};
            const QString detectorTool = Paths::toolPath("face_detector.py");
            if (QFile::exists(detectorTool) && QFile::exists(Paths::bundledRuntime() + "/face-landmarks/face_detection_full_range.tflite") &&
                !qEnvironmentVariableIsSet("SNAPCAM_DLIB_DETECTOR")) {
                options.detectorProgram = landmarkPython;
                options.detectorArguments = {detectorTool, "--serve"};
            }
        }
        segmentPython = Paths::helperPython("segmentation");
        segmentTool = Paths::toolPath("segment.py");
        hairPython = landmarkPython;
        hairTool = Paths::toolPath("hair_mask.py");
        hairModel = Paths::bundledRuntime() + "/hair-mask/selfie_multiclass_256x256.tflite";
        return lens.load(file.readAll(), options, 0, error);
    }
    QImage render(const QImage &frame, double time) override
    {
        QString error;
        QElapsedTimer clock;
        clock.start();
        // The helper works on the mask while the faces are tracked; the renderer
        // collects it through `liveBodyMask` just before drawing.
        awaitedMask = segmenter.started() ? segmenter.submit(frame) : 0;
        awaitedHair = hairMasker.started() ? hairMasker.submit(frame) : 0;
        const double maskMs = clock.nsecsElapsed() / 1e6;
        GpuLensReport report;
        QImage drawn = lens.render(frame, time, &report, error);
        previewFrameImage = report.preview;
        // SNAPCAM_SHOW_CANDIDE=1 draws the fitted Candide model over each face
        // and its head angles, for checking the fit by eye.
        static const bool showCandide = qEnvironmentVariableIsSet("SNAPCAM_SHOW_CANDIDE");
        const CandideModel &candide = lens.candideModel();
        if (!candide.isEmpty() && !drawn.isNull()) {
            const QList<CandideFit> fits = lens.last().headFits;
            headFits = fits;
            if (showCandide && !fits.isEmpty()) {
                if (drawn.format() != QImage::Format_RGB888 && drawn.format() != QImage::Format_ARGB32_Premultiplied)
                    drawn = drawn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                QPainter painter(&drawn);
                painter.setRenderHint(QPainter::Antialiasing);
                for (const CandideFit &fit : std::as_const(fits)) {
                    if (!fit.valid)
                        continue;
                    painter.setPen(QPen(QColor(0, 255, 120, 200), 1));
                    for (const auto &face : std::as_const(candide.faces))
                        painter.drawPolygon(QPolygonF({fit.vertices[face[0]], fit.vertices[face[1]], fit.vertices[face[2]]}));
                    painter.setPen(Qt::white);
                    painter.setFont(QFont("monospace", 14));
                    painter.drawText(fit.translation + QPointF(fit.scale * 0.8, -fit.scale),
                                     QStringLiteral("yaw %1  pitch %2  roll %3")
                                         .arg(fit.yaw, 0, 'f', 0).arg(fit.pitch, 0, 'f', 0).arg(fit.roll, 0, 'f', 0));
                }
            }
        }
        // The plan is known after the first frame; a script may also add a mask later.
        if (!segmenter.started() && !maskUnavailable) {
            const QStringList kinds = lens.maskKinds();
            if (kinds.contains("body") || kinds.contains("background")) {
                if (QFile::exists(segmentPython) && QFile::exists(segmentTool)) {
                    segmenter.start(segmentPython, {segmentTool, "--serve"});
                } else {
                    maskUnavailable = true;
                    note = QObject::tr("This Lens needs a person mask: run tools/setup-segmentation.");
                }
            }
        }
        // A Lens that hides the wearer's hair needs a hair mask (tools/setup-hair-mask); without one it is worn over the hair.
        if (!hairMasker.started() && !hairUnavailable && lens.maskKinds().contains("hair")) {
            if (QFile::exists(hairPython) && QFile::exists(hairTool) && QFile::exists(hairModel)) {
                hairMasker.start(hairPython, {hairTool, "--serve"});
            } else {
                hairUnavailable = true;
                fprintf(stderr, "This Lens hides the wearer's hair: run tools/setup-hair-mask for that.\n");
            }
        }
        // SNAPCAM_RECORD_FRAMES=DIR saves the first 1800 camera frames as JPEG, for
        // replaying a tracking fault with tests/facetracker_check.cpp.
        static const QString recordTo = qEnvironmentVariable("SNAPCAM_RECORD_FRAMES");
        if (!recordTo.isEmpty() && recorded < 1800 && QDir().mkpath(recordTo))
            frame.save(QDir(recordTo).filePath(QStringLiteral("frame-%1.jpg").arg(recorded++, 5, 10, QChar('0'))), "JPG", 92);
        // SNAPCAM_GPU_STATS=1 prints timing every 60 frames, for checking the live path.
        static const bool stats = qEnvironmentVariableIsSet("SNAPCAM_GPU_STATS");
        if (stats) {
            for (const QString &event : lens.takeTrackingEvents())
                fprintf(stderr, "  tracking, %s\n", qPrintable(event));
            spent += clock.nsecsElapsed();
            failures += drawn.isNull();
            const GpuLensReport &last = lens.last();
            parts[0] += maskMs + last.maskMs, parts[1] += last.scriptMs, parts[2] += last.resolveMs, parts[3] += last.trackMs,
                parts[4] += last.drawMs;
            if (++frames % 60 == 0) {
                const QString problem = segmenter.problem();
                fprintf(stderr, "gpu engine: %d frames, mean %.1f ms, %d not drawn, %d masks%s%s%s%s\n", frames,
                        spent / 60 / 1e6, failures, segmenter.count(), problem.isEmpty() ? "" : ", ", qPrintable(problem),
                        error.isEmpty() ? "" : ", last error: ", qPrintable(error));
                fprintf(stderr, "  of which mask %.1f, scripts %.1f, resolve %.1f, tracking %.1f, drawing %.1f; %s\n", parts[0] / 60,
                        parts[1] / 60, parts[2] / 60, parts[3] / 60, parts[4] / 60, qPrintable(lens.trackingSummary()));
                if (!headFits.isEmpty() && headFits.first().valid)
                    fprintf(stderr, "  head: yaw %.0f, pitch %.0f, roll %.0f degrees; fit residual %.3f; jaw drop %.2f\n",
                            headFits.first().yaw, headFits.first().pitch, headFits.first().roll, headFits.first().residual,
                            headFits.first().animation.value(2));
                spent = 0;
                std::fill(std::begin(parts), std::end(parts), 0.0);
            }
        }
        return drawn;
    }
    void resetTracking() override { lens.resetTracking(); }
    QImage previewFrame() const override { return previewFrameImage; }
    void tap(QPointF position) override { lens.tap(position); }
    void touch(QPointF position, int phase) override { lens.touch(position, phase); }
    QList<LensSound> takeSounds() override { return lens.takeSounds(); }
    QList<LensHint> takeHints() override { return lens.takeHints(); }
    bool needsPhoto() const override { return lens.needsPhoto(); }
    void setPickedImage(const QString &texture, const QImage &image) override { lens.setPickedImage(texture, image); }
    QList<LensPhotoRequest> takePhotos() override { return lens.takePhotos(); }
    void imagePicked(const QString &texture) override { lens.imagePicked(texture); }
    QString status() const override { return note; }

private:
    QImage previewFrameImage;
    GpuLensRenderer lens;
    Segmenter segmenter;
    QString segmentPython, segmentTool;
    Segmenter hairMasker;
    QString hairPython, hairTool, hairModel;
    int awaitedHair = 0;
    bool hairUnavailable = false;
    bool maskUnavailable = false;
    int awaitedMask = 0;
    int recorded = 0;
    QList<CandideFit> headFits;
    QString note;
    int frames = 0, failures = 0;
    qint64 spent = 0;
    double parts[5] = {};
};

int main(int argc, char **argv)
{
    // --try-effect FILE.glsl IN.png OUT.png [WHERE [MASK.png]] draws one of SnapKam's own
    // effects on a still picture, three frames on, for looking at an effect without a camera.
    if (argc >= 5 && QByteArrayView(argv[1]) == "--try-effect") {
        QGuiApplication app(argc, argv);
        const QImage picture(QString::fromLocal8Bit(argv[3]));
        if (picture.isNull()) {
            fprintf(stderr, "Cannot read the picture.\n");
            return 1;
        }
        EffectStage stage;
        // FILE may be several files joined by commas: a stack, first drawn first.
        QList<EffectStage::Layer> layers;
        for (const QString &path : QString::fromLocal8Bit(argv[2]).split(',')) {
            QFile each(path);
            if (!each.open(QIODevice::ReadOnly)) {
                fprintf(stderr, "Cannot read %s.\n", qPrintable(path));
                return 1;
            }
            layers.append({QString::fromUtf8(each.readAll()), argc > 5 ? atoi(argv[5]) : 0, 0.7f});
        }
        stage.setLayers(layers);
        if (argc > 6)
            stage.setMask(QImage(QString::fromLocal8Bit(argv[6])).scaled(picture.size()));
        QImage out;
        for (int i = 0; i < 3; ++i)
            out = stage.apply(picture, picture, 2.0 + i / 30.0);
        if (!stage.problem().isEmpty()) {
            fprintf(stderr, "%s\n", qPrintable(stage.problem()));
            return 1;
        }
        return out.save(QString::fromLocal8Bit(argv[4])) ? 0 : 1;
    }
    if (argc == 3 && QByteArrayView(argv[1]) == "--dump-scene") {
        QFile file(QString::fromLocal8Bit(argv[2]));
        if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024) {
            fprintf(stderr, "Expected a scene.scn file up to 16 MiB.\n");
            return 2;
        }
        QString error;
        const auto data = file.read(16 * 1024 * 1024 + 1);
        if (data.size() > 16 * 1024 * 1024) {
            fprintf(stderr, "Scene exceeds 16 MiB.\n");
            return 2;
        }
        const auto root = decodeSceneRecords(data, error);
        if (root.isEmpty()) {
            fprintf(stderr, "%s\n", qPrintable(error));
            return 2;
        }
        const auto json = QJsonDocument(root).toJson();
        return fwrite(json.constData(), 1, json.size(), stdout) == size_t(json.size()) && fflush(stdout) == 0 ? 0 : 1;
    }
    for (int i=1;i<argc;++i)
        if (QByteArrayView(argv[i]) == "--render-frame" || QByteArrayView(argv[i]).startsWith("--render-frame=")
            || QByteArrayView(argv[i]) == "--import-to-catalog"
            || QByteArrayView(argv[i]).startsWith("--import-to-catalog=")
            || QByteArrayView(argv[i]) == "--import-lens"
            || QByteArrayView(argv[i]).startsWith("--import-lens=")
            || QByteArrayView(argv[i]) == "--serve-frames")
            qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    app.setApplicationDisplayName("SnapKam");
    app.setApplicationName("snapkam");
    // The interface keeps its own few settings (QML Settings) in the same file.
    app.setOrganizationName("snapkam");
    app.setDesktopFileName("snapkam");
    // Settings kept under the program's earlier name ("snapcam", "native") are taken over once.
    {
        QSettings current("snapkam", "snapkam"), earlier("snapcam", "native");
        if (current.allKeys().isEmpty() && !earlier.allKeys().isEmpty()) {
            const QStringList keys = earlier.allKeys();
            for (const QString &key : keys)
                current.setValue(key, earlier.value(key));
            current.sync();
        }
    }
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"manage", "Open the Wine camera and local Lens catalog manager."});
    parser.addOption({"import-to-catalog", "Download a Snapchat Lens into the local Wine catalog.", "link"});
    parser.addOption({"import-lens", "Add a Lens from this computer to the local catalog: a Lens studio project "
                                     "folder or a Lens archive. Importing it again replaces it.", "path"});
    parser.addOption({"render-frame", "Render one source image using the native camera pipeline.", "image"});
    parser.addOption({"save-frame", "Save the rendered frame as a new PNG.", "png"});
    parser.addOption({"time", "Animation time in seconds for --render-frame.", "seconds", "0"});
    parser.addOption({"set", "With --gpu-post-effects, replace a material value a script would set: "
                             "MATERIAL.property=v[,v...]. May be repeated.", "assignment"});
    parser.addOption({"segmentation-mask", "With --gpu-post-effects, a mask image for cameras that draw through a "
                                           "segmentation mask: KIND=FILE, for example body=mask.png. White is inside. "
                                           "May be repeated.", "assignment"});
    parser.addOption({"face-points", "With --gpu-post-effects and --face-model, use these face points instead of the "
                                     "tracked ones (JSON: faces of 75 [x, y] pairs in frame pixels).", "json"});
    parser.addOption({"dump-face-points", "With --gpu-post-effects and --face-model, write the face points used.", "json"});
    parser.addOption({"run-scripts", "With --gpu-post-effects, run the startup part of the Lens's scripts and apply "
                                     "the material values they set."});
    parser.addOption({"frames", "With --gpu-post-effects, draw this many frames 1/30 s apart and save the last.", "count", "1"});
    parser.addOption({"frame-step", "With --frames, the time between frames in seconds (default 1/30). The captures of the "
                                    "original client were drawn about 0.15 s apart.", "seconds"});
    parser.setApplicationDescription("Use --dump-scene <scene.scn> alone to print v2 scene records as JSON.");
    parser.addOption({"test-pattern", "Start with synthetic camera input."});
    parser.addOption({"still", "Start with this picture in place of the camera (shown as the test pattern source).", "image"});
    parser.addOption({"output-device", "Start sending frames to the given V4L2 loopback device.", "path"});
    parser.addOption({"color-lut", "Apply a 256x16 Lens Studio color lookup PNG.", "png"});
    parser.addOption({"face-model", "Use this dlib 68-point landmark predictor with an archived Lens.", "dat"});
    parser.addOption({"core-resources", "Snap Camera CoreResources.bundle directory for face triangulation.", "dir"});
    parser.addOption({"lens-archive", "Load supported effects from a cached Lens archive.", "zip"});
    parser.addOption({"color-mask", "Modulate the color pass with a PNG's red channel.", "png"});
    parser.addOption({"retouch", "Initial retouch intensity from 0 to 1.", "amount", "0"});
    parser.addOption({"gpu-engine", "Draw Lenses with the GPU engine (the archive's own shaders and scripts). The "
                                    "default for the live app; give it to use the engine with --render-frame."});
    parser.addOption({"tap-frame", "With --gpu-post-effects and --frames, tap the middle of the picture before this frame.", "index"});
    parser.addOption({"drag-frames", "With --gpu-post-effects and --frames, drag along a curved path on the face from this frame to that one.", "first,last"});
    parser.addOption({"picked-image", "With --gpu-post-effects, the picture a Lens's image picker gets.", "image"});
    parser.addOption({"cpu-engine", "Use the older CPU renderer in the live app instead of the GPU engine."});
    parser.addOption({"gpu-post-effects", "Experimental: with --render-frame, draw the archive's enabled post effects "
                      "with its own shaders. Needs --lens-archive and --core-resources."});
    parser.addOption({"serve-frames", "Stream raw RGBA frames on stdin and draw them with the GPU engine; each frame "
                      "comes back on stdout. Needs --lens-archive and --core-resources."});
    parser.process(app);
    // The faint box around a Lens's flames and glows is taken away in the live window and kept in
    // single pictures, which are compared with the original client's. SNAPCAM_LEVEL_GLOW=0 or 1 decides either way.
    setLevelGlowPictures(qEnvironmentVariableIsSet("SNAPCAM_LEVEL_GLOW") ? qEnvironmentVariableIntValue("SNAPCAM_LEVEL_GLOW") != 0
                                                                         : !parser.isSet("render-frame"));
    Paths::exportForHelpers();
    const QDir workspace(Paths::installRoot());
    if (parser.isSet("import-to-catalog")) {
        const auto result = importIntoLensCatalog(parser.value("import-to-catalog"),
            QDir(Paths::userRuntime() + "/ravenous-catalog"));
        fprintf(result.success ? stdout : stderr, "%s\n", qPrintable(result.message));
        if (result.success && !describeCatalogLens(workspace, result.id))
            fprintf(stderr, "Its kinds and preview picture were not made (tools/lens_tags.py, tools/lens_thumbnails.py).\n");
        return result.success ? 0 : 1;
    }
    if (parser.isSet("import-lens")) {
        const auto result = importFileIntoLensCatalog(parser.value("import-lens"), QDir(workspace.filePath("runtime/ravenous-catalog")));
        fprintf(result.success ? stdout : stderr, "%s\n", qPrintable(result.message));
        if (result.success && !describeCatalogLens(workspace, result.id))
            fprintf(stderr, "Its kinds and preview picture were not made (tools/lens_tags.py, tools/lens_thumbnails.py).\n");
        return result.success ? 0 : 1;
    }
    if (parser.isSet("manage")) {
#ifdef Q_OS_WIN
        fprintf(stderr, "The Wine manager is only available on Linux.\n");
        return 2;
#endif
        QQuickStyle::setStyle("Material");
        LensManager backend(workspace);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Manager.qml"));
        return engine.rootObjects().isEmpty() ? 1 : app.exec();
    }
    bool validIntensity = false;
    const double intensity = parser.value("retouch").toDouble(&validIntensity);
    if (!validIntensity || !(intensity >= 0 && intensity <= 1)) {
        fprintf(stderr, "Retouch intensity must be between 0 and 1.\n");
        return 2;
    }

    QQuickStyle::setStyle("Material");
    // The live app draws with the GPU engine. Single-frame rendering keeps the CPU
    // renderer unless the engine is asked for, as the tools that compare the two expect.
    const bool singleFrame = parser.isSet("render-frame") || parser.isSet("save-frame");
    if (parser.isSet("gpu-engine") || (!singleFrame && !parser.isSet("cpu-engine"))) {
        LensRenderer::engineFactory = [](const QString &path, const QString &faceModel, const QString &coreResources,
                                         QString &error) -> std::unique_ptr<LensEngine> {
            auto engine = std::make_unique<GpuLiveEngine>();
            if (!engine->load(path, faceModel, coreResources, error))
                return nullptr;
            return engine;
        };
    }
    auto initialRenderer = std::make_shared<LensRenderer>();
    auto &renderer = *initialRenderer;

    if (parser.isSet("lens-archive") && parser.isSet("color-lut"))
        parser.showHelp(2);
    if (parser.isSet("render-frame") && !parser.isSet("lens-archive") &&
        (parser.isSet("face-model") || parser.isSet("core-resources"))) {
        fprintf(stderr, "Face tracking options require --lens-archive.\n");
        return 2;
    }
    if (parser.isSet("gpu-post-effects")) {
        if (!parser.isSet("render-frame") || !parser.isSet("save-frame") || !parser.isSet("lens-archive") ||
            !parser.isSet("core-resources")) {
            fprintf(stderr, "--gpu-post-effects requires --render-frame, --save-frame, --lens-archive and --core-resources.\n");
            return 2;
        }
        bool validTime = false;
        const double time = parser.value("time").toDouble(&validTime);
        bool validFrames = false;
        const int frameCount = parser.value("frames").toInt(&validFrames);
        if (!validFrames || frameCount < 1 || frameCount > 600) {
            fprintf(stderr, "--frames takes a count from 1 to 600.\n");
            return 2;
        }
        bool validStep = true;
        const double frameStep = parser.isSet("frame-step") ? parser.value("frame-step").toDouble(&validStep) : 1.0 / 30;
        if (!validStep || frameStep <= 0 || frameStep > 1) {
            fprintf(stderr, "--frame-step takes a time in seconds, above 0 and up to 1.\n");
            return 2;
        }
        const QImage input(parser.value("render-frame"));
        QFile archive(parser.value("lens-archive"));
        if (!validTime || input.isNull() || !archive.open(QIODevice::ReadOnly) || archive.size() > 16 * 1024 * 1024) {
            fprintf(stderr, "Provide a readable image, a Lens archive up to 16 MiB, and a numeric time.\n");
            return 2;
        }
        QString error;
        GpuLensOptions options;
        options.coreResources = parser.value("core-resources");
        options.faceMeshPath = lensFaceMeshPath(parser.value("lens-archive"));
        options.facePatchesPath = lensFacePatchesPath(parser.value("lens-archive"));
        options.faceModel = parser.value("face-model");
        // SNAPCAM_FACE_MESH_TRACKER=1 follows the face with the face mesh model here too, as the live app does.
        // Our own Mesh_V3 is fitted from those 468 points, so a still needs the helper as well.
        const bool ownFaceMesh = QFile::exists(QDir(options.coreResources).filePath("TrackingData/Mesh_V3/OwnFaceMesh.bin"));
        if ((qEnvironmentVariableIntValue("SNAPCAM_FACE_MESH_TRACKER") || ownFaceMesh) && !options.faceModel.isEmpty()) {
            // Looked for where the live app looks, and from the working directory
            // (a copy of the program run from elsewhere in the workspace finds it that way).
            QString landmarkPython = Paths::helperPython("face-landmarks");
            QString landmarkTool = Paths::toolPath("face_landmarks.py");
            if (!QFile::exists(landmarkPython) || !QFile::exists(landmarkTool)) {
#ifdef Q_OS_WIN
                landmarkPython = QDir::current().filePath("runtime/face-landmarks/venv/Scripts/python.exe");
#else
                landmarkPython = QDir::current().filePath("runtime/face-landmarks/venv/bin/python");
#endif
                landmarkTool = QDir::current().filePath("tools/face_landmarks.py");
            }
            if (!QFile::exists(landmarkPython) || !QFile::exists(landmarkTool))
                fprintf(stderr, "SNAPCAM_FACE_MESH_TRACKER: the face mesh helper was not found; the 68-point predictor is used.\n");
            if (QFile::exists(landmarkPython) && QFile::exists(landmarkTool)) {
                options.landmarkProgram = landmarkPython;
                options.landmarkArguments = {landmarkTool, "--serve"};
                {
                    const QString bodyPython = Paths::helperPython("pose-landmarks");
                    const QString bodyTool = Paths::toolPath("pose_landmarks.py");
                    if (QFile::exists(bodyPython) && QFile::exists(bodyTool)) {
                        options.bodyProgram = bodyPython;
                        options.bodyArguments = {bodyTool};
                        options.bodyWaitMs = 20000;
                    }
                }
                options.landmarkWaitMs = 20000;
            }
        }
        options.runScripts = parser.isSet("run-scripts");
        // A script that never returns ends this one-shot process. The live path abandons the scripts instead.
        options.endProcessOnScriptTimeout = true;
        // --set stands in for values a Lens script assigns at run time.
        for (const QString &text : parser.values("set")) {
            const int dot = text.lastIndexOf('.', text.indexOf('=')), equals = text.indexOf('=');
            GpuLensOptions::Assignment assignment{text.left(dot), text.mid(dot + 1, equals - dot - 1), {}};
            bool numeric = dot > 0 && equals > dot + 1;
            for (const QString &part : text.mid(equals + 1).split(',')) {
                bool ok = false;
                assignment.values.append(part.toFloat(&ok));
                numeric = numeric && ok;
            }
            if (!numeric) {
                fprintf(stderr, "--set takes MATERIAL.property=v[,v...].\n");
                return 2;
            }
            options.assignments.append(assignment);
        }
        for (const QString &text : parser.values("segmentation-mask")) {
            const int equals = text.indexOf('=');
            const QImage image(text.mid(equals + 1));
            if (equals < 1 || image.isNull()) {
                fprintf(stderr, "--segmentation-mask takes KIND=FILE with a readable image.\n");
                return 2;
            }
            options.masks.insert(text.left(equals), image);
        }
        // For studying the face fit: replace the tracked points, or write them out.
        // Both files hold a JSON array of faces, each 75 [x, y] pairs in frame pixels.
        if (parser.isSet("face-points") && parser.isSet("face-model")) {
            QFile pointsFile(parser.value("face-points"));
            const auto stored = pointsFile.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(pointsFile.readAll()).array()
                                                                     : QJsonArray();
            options.overrideFaces = true;
            for (const auto &entry : stored) {
                const auto list = entry.toArray();
                FacePoints points;
                if (list.size() != int(points.size())) {
                    fprintf(stderr, "--face-points takes faces of 75 [x, y] pairs.\n");
                    return 2;
                }
                for (int i = 0; i < list.size(); ++i)
                    points[i] = QPointF(list.at(i).toArray().at(0).toDouble(), list.at(i).toArray().at(1).toDouble());
                options.faces.append(points);
            }
        }
        if (parser.isSet("picked-image")) {
            const QImage picked(parser.value("picked-image"));
            if (!picked.isNull())
                setImagePickerImage(QString(), picked);
        }
        GpuLensRenderer lens;
        if (!lens.load(archive.readAll(), options, time, error)) {
            fprintf(stderr, "%s\n", qPrintable(error));
            return 2;
        }
        fprintf(stderr, "renderer: %s\n", qPrintable(lens.rendererName()));
        // With --frames N the Lens is drawn N times, 1/30 second apart, and render
        // targets keep their contents between frames. The last frame is reported and saved.
        const QImage cameraFrame = prepareCameraFrame(input, LensRenderer::defaultOutputSize, true);
        QImage frame;
        GpuLensReport report;
        // --tap-frame N taps the middle of the picture before frame N, as a click on the preview would.
        const int tapFrame = parser.isSet("tap-frame") ? parser.value("tap-frame").toInt() : -1;
        // --drag-frames FIRST,LAST drags a curved path over the face between those frames,
        // as a finger would: start, moves, end. A curved path, not a straight one: some
        // Lenses' own maths (a slerp through the drag) divides by sin 0 on a straight line.
        int dragFirst = -1, dragLast = -1;
        if (parser.isSet("drag-frames")) {
            const QStringList parts = parser.value("drag-frames").split(',');
            bool firstOk = false, lastOk = false;
            if (parts.size() == 2) {
                dragFirst = parts[0].trimmed().toInt(&firstOk);
                dragLast = parts[1].trimmed().toInt(&lastOk);
            }
            if (!firstOk || !lastOk || dragFirst < 0 || dragLast <= dragFirst || dragLast >= frameCount) {
                fprintf(stderr, "--drag-frames takes FIRST,LAST inside --frames, with LAST after FIRST.\n");
                return 2;
            }
        }
        for (int index = 0; index < frameCount; ++index) {
            if (index == tapFrame)
                lens.tap(QPointF(0.5, 0.5));
            if (dragFirst >= 0 && index >= dragFirst && index <= dragLast) {
                const double t = double(index - dragFirst) / double(dragLast - dragFirst);
                const double pi = 3.141592653589793;
                const QPointF at(0.40 + 0.20 * t, 0.62 - 0.06 * std::sin(pi * t));
                lens.touch(at, index == dragFirst ? 0 : index == dragLast ? 2 : 1);
            }
            frame = lens.render(cameraFrame, time + index * frameStep, &report, error);
            if (frame.isNull()) {
                fprintf(stderr, "%s\n", qPrintable(error));
                return index == 0 ? 2 : 1;
            }
            if (index == 0 && !options.assignments.isEmpty() && !report.assigned) {
                fprintf(stderr, "--set matched no material value with that name and size.\n");
                return 2;
            }
        }
        const bool trackFaces = lens.tracksFaces();
        if (trackFaces)
            fprintf(stderr, "faces: %d\n", int(report.faces.size()));
        if (parser.isSet("dump-face-points") && trackFaces) {
            QJsonArray all;
            for (const auto &points : std::as_const(report.faces)) {
                QJsonArray list;
                for (const auto &point : points)
                    list.append(QJsonArray{point.x(), point.y()});
                all.append(list);
            }
            QFile pointsFile(parser.value("dump-face-points"));
            if (!pointsFile.open(QIODevice::WriteOnly) || pointsFile.write(QJsonDocument(all).toJson(QJsonDocument::Compact)) < 0) {
                fprintf(stderr, "Could not write the face points.\n");
                return 1;
            }
        }
        for (const auto &text : std::as_const(report.lines))
            fprintf(stderr, "%s\n", qPrintable(text));
        // Script outcomes after the last frame. Repeated writes of one property are
        // shown once, with the last value and the number of writes.
        for (const auto &run : lens.scripts().runs) {
            const QString outcome = !run.error.isEmpty() ? "failed: " + run.error
                                    : run.waiting.isEmpty() ? QStringLiteral("ran")
                                                            : "ran, waits for " + run.waiting.join(", ");
            fprintf(stderr, "script: \"%s\" %s: %s\n", qPrintable(run.object), qPrintable(run.sources.join(", ")),
                    qPrintable(outcome));
        }
        QStringList writeKeys;
        QHash<QString, QPair<QString, int>> writeLines;
        for (const auto &write : lens.scripts().writes) {
            const QString key = write.kind + write.target + write.name;
            if (!writeLines.contains(key))
                writeKeys.append(key);
            auto &entry = writeLines[key];
            entry.first = QStringLiteral("script write %1: %2 %3.%4 = %5 (%6)")
                              .arg(write.applied ? "applied" : "not applied", write.kind, write.type, write.name,
                                   QString::fromUtf8(QJsonDocument(QJsonArray{write.value}).toJson(QJsonDocument::Compact)), write.target);
            ++entry.second;
        }
        for (const auto &key : std::as_const(writeKeys))
            fprintf(stderr, "%s%s\n", qPrintable(writeLines[key].first),
                    writeLines[key].second > 1 ? qPrintable(QStringLiteral(" (x%1)").arg(writeLines[key].second)) : "");
        fprintf(stderr, "post effects drawn: %d, skipped: %d\n", report.drawn, report.skipped);
        if (report.imageDrawn || report.imageSkipped)
            fprintf(stderr, "images drawn: %d, skipped: %d\n", report.imageDrawn, report.imageSkipped);
        if (trackFaces)
            fprintf(stderr, "face effects drawn: %d, skipped: %d, without a tracked face: %d\n", report.faceDrawn,
                    report.faceSkipped, report.faceAbsent);
        QFile file(parser.value("save-frame"));
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || !frame.save(&file, "PNG")) {
            fprintf(stderr, "Failed to write frame.\n");
            return 1;
        }
        return report.skipped || report.faceSkipped || report.imageSkipped || report.maskSkipped ? 3 : 0;
    }
    if (parser.isSet("serve-frames")) {
        if (!parser.isSet("lens-archive") || !parser.isSet("core-resources")) {
            fprintf(stderr, "--serve-frames requires --lens-archive and --core-resources.\n");
            return 2;
        }
        QFile archive(parser.value("lens-archive"));
        if (!archive.open(QIODevice::ReadOnly) || archive.size() > 16 * 1024 * 1024) {
            fprintf(stderr, "Provide a readable Lens archive up to 16 MiB.\n");
            return 2;
        }
        GpuLensOptions options;
        options.coreResources = parser.value("core-resources");
        options.faceMeshPath = lensFaceMeshPath(parser.value("lens-archive"));
        options.facePatchesPath = lensFacePatchesPath(parser.value("lens-archive"));
        options.faceModel = parser.value("face-model");
        if (options.faceModel.isEmpty()) {
            const QDir bin(QCoreApplication::applicationDirPath());
            options.faceModel = bin.filePath("face-deps/share/shape_predictor_68_face_landmarks.dat");
        }
        if (!options.faceModel.isEmpty() && !QFile::exists(options.faceModel))
            options.faceModel.clear();
        // Our own Mesh_V3 is fitted from the 468 points the face mesh helper follows.
        const bool ownFaceMesh = QFile::exists(QDir(options.coreResources).filePath("TrackingData/Mesh_V3/OwnFaceMesh.bin"));
        if ((qEnvironmentVariableIntValue("SNAPCAM_FACE_MESH_TRACKER") || ownFaceMesh) && !options.faceModel.isEmpty()) {
            const QDir bin(QCoreApplication::applicationDirPath());
            const QString landmarkPython = bin.filePath("../../runtime/face-landmarks/venv/bin/python");
            const QString landmarkTool = bin.filePath("../../tools/face_landmarks.py");
            if (QFile::exists(landmarkPython) && QFile::exists(landmarkTool)) {
                options.landmarkProgram = landmarkPython;
                options.landmarkArguments = {landmarkTool, "--serve"};
                {
                    const QString bodyPython = Paths::helperPython("pose-landmarks");
                    const QString bodyTool = Paths::toolPath("pose_landmarks.py");
                    if (QFile::exists(bodyPython) && QFile::exists(bodyTool)) {
                        options.bodyProgram = bodyPython;
                        options.bodyArguments = {bodyTool};
                        options.bodyWaitMs = 20000;
                    }
                }
                options.landmarkWaitMs = 20000;
            }
        }
        options.runScripts = true;
        options.endProcessOnScriptTimeout = false;
        options.scriptTimeoutMs = 3000;
        for (const QString &text : parser.values("segmentation-mask")) {
            const int equals = text.indexOf('=');
            const QImage image(text.mid(equals + 1));
            if (equals < 1 || image.isNull()) {
                fprintf(stderr, "--segmentation-mask takes KIND=FILE with a readable image.\n");
                return 2;
            }
            options.masks.insert(text.left(equals), image);
        }
        QString error;
        GpuLensRenderer lens;
        if (!lens.load(archive.readAll(), options, 0.0, error)) {
            fprintf(stderr, "%s\n", qPrintable(error));
            return 2;
        }
        fprintf(stderr, "serve-frames: %s\n", qPrintable(lens.rendererName()));
        setvbuf(stdin, nullptr, _IONBF, 0);
        setvbuf(stdout, nullptr, _IONBF, 0);
        double time = 0.0;
        quint32 header[4];
        while (fread(header, sizeof(quint32), 4, stdin) == 4) {
            const quint32 magic = qFromLittleEndian(header[0]);
            const quint32 width = qFromLittleEndian(header[1]);
            const quint32 height = qFromLittleEndian(header[2]);
            if (magic != 0x4c534631u || width == 0 || height == 0 || width > 4096 || height > 4096) {
                fprintf(stderr, "serve-frames: bad frame header.\n");
                return 2;
            }
            const qsizetype bytes = qsizetype(width) * height * 4;
            QByteArray pixels(bytes, Qt::Uninitialized);
            if (fread(pixels.data(), 1, size_t(bytes), stdin) != size_t(bytes))
                break;
            QImage input(reinterpret_cast<const uchar *>(pixels.constData()), int(width), int(height),
                         QImage::Format_RGBA8888);
            const QImage cameraFrame = prepareCameraFrame(input, input.size(), true);
            GpuLensReport report;
            QImage frame = lens.render(cameraFrame, time, &report, error);
            // SNAPCAM_SERVE_REPORT=N prints what the Nth frame drew, for checking a replay.
            static const int reported = qEnvironmentVariableIntValue("SNAPCAM_SERVE_REPORT");
            static int served = 0;
            if (++served == reported)
                for (const QString &text : std::as_const(report.lines))
                    fprintf(stderr, "%s\n", qPrintable(text));
            time += 1.0 / 30.0;
            if (frame.isNull()) {
                const quint32 failure[4] = {qToLittleEndian(0x4c534631u), 0, 0, qToLittleEndian(1u)};
                fwrite(failure, sizeof(quint32), 4, stdout);
                fflush(stdout);
                continue;
            }
            frame = frame.convertToFormat(QImage::Format_RGBA8888);
            const quint32 reply[4] = {qToLittleEndian(0x4c534631u), qToLittleEndian(quint32(frame.width())),
                                      qToLittleEndian(quint32(frame.height())), 0};
            fwrite(reply, sizeof(quint32), 4, stdout);
            for (int y = 0; y < frame.height(); ++y)
                fwrite(frame.constScanLine(y), 1, size_t(frame.width()) * 4, stdout);
            fflush(stdout);
        }
        return 0;
    }
    QString archiveError;
    if (parser.isSet("lens-archive") && !renderer.loadArchive(parser.value("lens-archive"), archiveError,
                                                                parser.value("face-model"), parser.value("core-resources"))) {
        fprintf(stderr, "%s\n", qPrintable(archiveError));
        return 2;
    }
    if (parser.isSet("retouch"))
        renderer.retouchIntensity = intensity;
    if (parser.isSet("color-lut") && !renderer.loadColorLut(parser.value("color-lut"))) {
        qCritical("Could not read the color LUT. Supply a 256x16 PNG.");
        return 2;
    }
    if (parser.isSet("color-mask") &&
        (!renderer.hasColorLut() || !renderer.loadColorMask(parser.value("color-mask")))) {
        fprintf(stderr, "A color mask requires a loaded color grade and a PNG up to 4096x4096.\n");
        return 2;
    }
    if (parser.isSet("render-frame") || parser.isSet("save-frame") || parser.isSet("time")) {
        if (!parser.isSet("render-frame") || !parser.isSet("save-frame") ||
            parser.isSet("output-device") || parser.isSet("test-pattern") || parser.isSet("still")) {
            fprintf(stderr, "Frame rendering requires --render-frame and --save-frame.\n");
            return 2;
        }
        // A directory of recorded camera frames (SNAPCAM_RECORD_FRAMES) is drawn
        // frame by frame, 1/30 s apart, into the directory given to --save-frame.
        if (QFileInfo(parser.value("render-frame")).isDir()) {
            const QDir source(parser.value("render-frame")), target(parser.value("save-frame"));
            if (!QDir().mkpath(target.path())) {
                fprintf(stderr, "Could not create %s.\n", qPrintable(target.path()));
                return 1;
            }
            int index = 0;
            for (const QString &name : source.entryList({"*.jpg", "*.png"}, QDir::Files, QDir::Name)) {
                const QImage recorded(source.filePath(name));
                if (recorded.isNull())
                    continue;
                const QImage drawn = renderer.render(recorded, index++ / 30.0);
                if (drawn.isNull() || !drawn.save(target.filePath(QFileInfo(name).completeBaseName() + ".jpg"), "JPG", 90)) {
                    fprintf(stderr, "Failed to draw or write %s.\n", qPrintable(name));
                    return 1;
                }
            }
            return 0;
        }
        bool valid = false;
        const double time = parser.value("time").toDouble(&valid);
        const QImage input(parser.value("render-frame"));
        if (!valid || !std::isfinite(time) || time<0 || input.isNull()) {
            fprintf(stderr, "Provide a readable image and a finite, nonnegative animation time.\n");
            return 2;
        }
        // --frames draws that many frames 1/30 s apart and keeps the last, as --gpu-post-effects does.
        const int frameCount = qBound(1, parser.value("frames").toInt(), 600);
        QImage frame;
        for (int index = 0; index < frameCount; ++index)
            frame = renderer.render(input, time + index / 30.0);
        QFile file(parser.value("save-frame"));
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            fprintf(stderr, "%s\n", qPrintable(file.errorString()));
            return 1;
        }
        if (!frame.save(&file, "PNG") || !file.flush()) {
            file.remove();
            fprintf(stderr, "Failed to write frame.\n");
            return 1;
        }
        return 0;
    }
    CameraController controller(std::move(initialRenderer), parser.value("lens-archive"),
                                parser.value("face-model"), parser.value("core-resources"),
                                parser.value("color-mask"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("backend", &controller);
    engine.rootContext()->setContextProperty("startWithPattern", parser.isSet("test-pattern") || parser.isSet("still"));
    // For pictures of the interface: SNAPCAM_START_TAB=effects (or favorites, all) opens that page.
    engine.rootContext()->setContextProperty("startTab", qEnvironmentVariable("SNAPCAM_START_TAB"));
    // The Discover page's test hooks: a search to make on opening, and what to do
    // with its first result ("preview" or "import"), for checking it unattended.
    engine.rootContext()->setContextProperty("discoverQuery", qEnvironmentVariable("SNAPCAM_DISCOVER_QUERY"));
    engine.rootContext()->setContextProperty("discoverAction", qEnvironmentVariable("SNAPCAM_DISCOVER_ACTION"));
    if (parser.isSet("still"))
        controller.still = QImage(parser.value("still"));
    engine.load(QUrl("qrc:/Main.qml"));
    // SNAPCAM_SCREENSHOT=FILE.png saves a picture of the window after four
    // seconds (or SNAPCAM_SCREENSHOT_DELAY milliseconds) and quits, for checking
    // the interface without a display. The video area is only drawn on a real display.
    // SNAPCAM_WINDOW_SIZE=1440x900 holds the window at that size, so that a tiling
    // desktop leaves it alone and the picture has a known size.
    const QStringList fixedSize = qEnvironmentVariable("SNAPCAM_WINDOW_SIZE").split('x');
    if (fixedSize.size() == 2 && fixedSize[0].toInt() > 0 && fixedSize[1].toInt() > 0 && !engine.rootObjects().isEmpty())
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first())) {
            const QSize size(fixedSize[0].toInt(), fixedSize[1].toInt());
            window->setMinimumSize(size);
            window->setMaximumSize(size);
            window->resize(size);
        }
    const QString screenshot = qEnvironmentVariable("SNAPCAM_SCREENSHOT");
    if (!screenshot.isEmpty() && !engine.rootObjects().isEmpty())
        QTimer::singleShot(qEnvironmentVariable("SNAPCAM_SCREENSHOT_DELAY", "4000").toInt(), &app, [&engine, screenshot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
                window->grabWindow().save(screenshot);
            QCoreApplication::quit();
        });
    if (engine.rootObjects().isEmpty())
        return 1;
    if (parser.isSet("output-device"))
        controller.toggleOutput(parser.value("output-device"));
    return app.exec();
}

#include "main.moc"
