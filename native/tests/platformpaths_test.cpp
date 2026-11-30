#include "platformpaths.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>
#include <cstdlib>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}
static void touch(const QString &path)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    check(file.open(QIODevice::WriteOnly), "a test file is made");
}

int main()
{
    qunsetenv("SNAPKAM_RUNTIME");
    QTemporaryDir temporary;
    const QString root = QDir(temporary.path()).filePath("tree");

    // The source tree: the program is native/build/snapkam.
    QDir().mkpath(root + "/native/build");
    Paths::setAppDirForTest(root + "/native/build");
    check(Paths::installRoot() == root, "a build in the source tree finds the tree");
    check(!Paths::packaged(), "and is not the installed layout");
    check(Paths::bundledRuntime() == root + "/runtime", "bundled runtime of the tree");
    check(Paths::userRuntime() == root + "/runtime", "user runtime of the tree is the same folder");
    check(Paths::toolPath("segment.py") == root + "/tools/segment.py", "tools of the tree");
#ifndef Q_OS_WIN
    check(Paths::helperPython("face-landmarks") == root + "/runtime/face-landmarks/venv/bin/python",
          "helper Python of the tree is the setup script's venv");
    check(Paths::systemPython() == "python3", "plain python3 for the catalog tools");
#endif

    // Core resources: the first that exists, in order; otherwise where the download puts them.
    check(Paths::coreResources("/given") == "/given", "a given bundle is used as it is");
    check(Paths::coreResources("") == root + "/runtime/app/CoreResources.bundle",
          "without a bundle, the runtime's is named");
    QDir().mkpath(root + "/runtime/app/CoreResources.bundle");
    check(Paths::coreResources("") == root + "/runtime/app/CoreResources.bundle", "the runtime's bundle");
    QDir().mkpath(root + "/Snap Camera/CoreResources.bundle");
    check(Paths::coreResources("") == root + "/Snap Camera/CoreResources.bundle",
          "a Snap Camera folder in the tree comes first");
    // The engine's own resources (native/bin/make-own-bundle) come before Snap's, unless asked otherwise.
    touch(root + "/runtime/own-bundle/CoreResources.bundle/scenarium/std.glsl");
    check(Paths::coreResources("") == root + "/runtime/own-bundle/CoreResources.bundle", "the engine's own come first");
    qputenv("SNAPCAM_ORIGINAL_BUNDLE", "1");
    check(Paths::coreResources("") == root + "/Snap Camera/CoreResources.bundle", "SNAPCAM_ORIGINAL_BUNDLE=1 asks for Snap's");
    qunsetenv("SNAPCAM_ORIGINAL_BUNDLE");
    QDir(root + "/runtime/own-bundle").removeRecursively();

    // The face model: beside the program, then in the user runtime.
    const QString besideProgram = root + "/native/build/face-deps/share/shape_predictor_68_face_landmarks.dat";
    const QString downloaded = root + "/runtime/face-deps/shape_predictor_68_face_landmarks.dat";
    check(Paths::faceModel("") == besideProgram, "without a model, the one beside the program is named");
    touch(downloaded);
    check(Paths::faceModel("") == downloaded, "a downloaded model is found");
    touch(besideProgram);
    check(Paths::faceModel("") == besideProgram, "the one beside the program comes first");
    check(Paths::faceModel("/m.dat") == "/m.dat", "a given model is used as it is");

    qputenv("SNAPKAM_RUNTIME", QFile::encodeName(root + "/elsewhere"));
    check(Paths::userRuntime() == root + "/elsewhere", "SNAPKAM_RUNTIME wins");
    qunsetenv("SNAPKAM_RUNTIME");

    // The installed layout: the program sits beside tools/ (Windows, from the installer).
    const QString installed = QDir(temporary.path()).filePath("SnapKam");
    touch(installed + "/tools/face_landmarks.py");
    Paths::setAppDirForTest(installed);
    check(Paths::installRoot() == installed, "an installed program is its own root");
    check(Paths::packaged(), "and is the installed layout");
    check(Paths::bundledRuntime() == installed + "/runtime", "models ship in the install's runtime");
    check(Paths::faceModel("") == Paths::userRuntime() + "/face-deps/shape_predictor_68_face_landmarks.dat",
          "an installed program expects the downloaded face model");
    check(Paths::coreResources("") == Paths::userRuntime() + "/app/CoreResources.bundle",
          "and the downloaded resource files");
#ifdef Q_OS_WIN
    check(Paths::userRuntime() != installed + "/runtime" && Paths::userRuntime().endsWith("/SnapKam/runtime"),
          "an installed program keeps its own files in the user's folder");
    check(Paths::helperPython("face-landmarks") == installed + "/python/python.exe", "the bundled Python");
    check(Paths::systemPython() == installed + "/python/python.exe", "the bundled Python for catalog tools too");
#else
    check(Paths::userRuntime() == installed + "/runtime", "elsewhere the runtime stays beside it");
#endif

#ifndef Q_OS_WIN
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(root + "/config"));
    check(Paths::userEffects() == root + "/config/snapkam/effects", "user effects follow XDG_CONFIG_HOME");
#endif

    if (failures)
        return 1;
    printf("platformpaths tests passed\n");
    return 0;
}
