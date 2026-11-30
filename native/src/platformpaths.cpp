#include "platformpaths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>

namespace {
QString &testAppDir()
{
    static QString dir;
    return dir;
}
const char faceModelName[] = "shape_predictor_68_face_landmarks.dat";
}

namespace Paths {

void setAppDirForTest(const QString &dir)
{
    testAppDir() = dir;
}

QString appDir()
{
    const QString dir = testAppDir().isEmpty() ? QCoreApplication::applicationDirPath() : testAppDir();
    return QDir::cleanPath(QDir(dir).absolutePath());
}

QString installRoot()
{
    const QDir app(appDir());
    if (QFile::exists(app.filePath("tools/face_landmarks.py")))
        return app.absolutePath();
    return QDir::cleanPath(app.absoluteFilePath("../.."));
}

bool packaged()
{
    return installRoot() == appDir();
}

QString bundledRuntime()
{
    return installRoot() + "/runtime";
}

QString userRuntime()
{
    const QString given = qEnvironmentVariable("SNAPKAM_RUNTIME");
    if (!given.isEmpty())
        return QDir::cleanPath(QDir(given).absolutePath());
#ifdef Q_OS_WIN
    if (packaged())
        return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/SnapKam/runtime");
#endif
    return bundledRuntime();
}

QString toolPath(const QString &name)
{
    return installRoot() + "/tools/" + name;
}

QString helperPython(const QString &venv)
{
#ifdef Q_OS_WIN
    if (packaged())
        return installRoot() + "/python/python.exe";
    return bundledRuntime() + "/" + venv + "/venv/Scripts/python.exe";
#else
    return bundledRuntime() + "/" + venv + "/venv/bin/python";
#endif
}

QString systemPython()
{
#ifdef Q_OS_WIN
    return packaged() ? installRoot() + "/python/python.exe" : QStringLiteral("python");
#else
    return QStringLiteral("python3");
#endif
}

QString coreResources(const QString &given)
{
    if (!given.isEmpty())
        return given;
    // The engine's own resources first (native/bin/make-own-bundle): nothing of the original
    // client's is needed then. SNAPCAM_ORIGINAL_BUNDLE=1 asks for Snap's, for comparing the two.
    const QString own = bundledRuntime() + "/own-bundle/CoreResources.bundle";
    if (QFile::exists(own + "/scenarium/std.glsl") && !qEnvironmentVariableIntValue("SNAPCAM_ORIGINAL_BUNDLE"))
        return own;
    const QStringList candidates{installRoot() + "/Snap Camera/CoreResources.bundle",
                                 bundledRuntime() + "/app/CoreResources.bundle",
                                 userRuntime() + "/app/CoreResources.bundle"};
    for (const QString &candidate : candidates)
        if (QDir(candidate).exists())
            return candidate;
    return candidates.last();
}

QString faceModel(const QString &given)
{
    if (!given.isEmpty())
        return given;
    const QString besideProgram = appDir() + "/face-deps/share/" + faceModelName;
    const QString downloaded = userRuntime() + "/face-deps/" + faceModelName;
    if (QFile::exists(besideProgram))
        return besideProgram;
    if (QFile::exists(downloaded))
        return downloaded;
    return packaged() ? downloaded : besideProgram;
}

QString userEffects()
{
#ifdef Q_OS_WIN
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/effects";
#else
    return qEnvironmentVariable("XDG_CONFIG_HOME", QDir::homePath() + "/.config") + "/snapkam/effects";
#endif
}

void exportForHelpers()
{
#ifdef Q_OS_WIN
    if (!packaged())
        return;
    if (qEnvironmentVariableIsEmpty("SNAPKAM_RUNTIME"))
        qputenv("SNAPKAM_RUNTIME", QDir::toNativeSeparators(userRuntime()).toUtf8());
    qputenv("SNAPKAM_BIN", QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toUtf8());
    qputenv("SNAPKAM_FACE_MODEL", QDir::toNativeSeparators(faceModel(QString())).toUtf8());
    qputenv("SNAPKAM_CORE_RESOURCES", QDir::toNativeSeparators(coreResources(QString())).toUtf8());
    // The bundled Python is SnapKam's own: another Python's settings must not reach it.
    qunsetenv("PYTHONHOME");
    qunsetenv("PYTHONPATH");
    qputenv("PYTHONNOUSERSITE", "1");
#endif
}

} // namespace Paths
