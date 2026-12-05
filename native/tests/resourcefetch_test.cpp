#include "resourcefetch.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}
static bool near(double a, double b)
{
    return std::abs(a - b) < 1e-9;
}

int main()
{
    ResourceUpdate u = readResourceLine("progress installer 50 100");
    check(u.kind == ResourceUpdate::Progress && near(u.fraction, 0.4), "the installer is the first 80% of the job");
    check(u.text.startsWith("Downloading Snap Camera 1.21.0"), "and says what is downloading");
    u = readResourceLine("progress installer 52428800 104857600");
    check(u.text.contains("50 of 100 MB"), "in megabytes");
    u = readResourceLine("progress installer 3145728 0");
    check(u.kind == ResourceUpdate::Progress && u.fraction < 0 && u.text.contains("3 MB"), "without a size, how much so far");
    u = readResourceLine("progress extract 0 1");
    check(near(u.fraction, 0.8) && u.text.startsWith("Unpacking"), "unpacking comes next");
    u = readResourceLine("progress extract 1 1");
    check(near(u.fraction, 0.85), "and takes a little");
    u = readResourceLine("progress face-model 10 20");
    check(near(u.fraction, 0.925) && u.text.startsWith("Downloading the face model"), "the face model is last");
    u = readResourceLine("progress face-model-only 10 20");
    check(near(u.fraction, 0.5) && u.text.startsWith("Downloading the face model"),
          "with the program's own resources, the face model is the whole job");
    u = readResourceLine("error Could not find the installer. Try again later.");
    check(u.kind == ResourceUpdate::Error && u.text == "Could not find the installer. Try again later.", "errors are shown as given");
    u = readResourceLine("done\r");
    check(u.kind == ResourceUpdate::Done && near(u.fraction, 1), "done, with a Windows line end");
    check(readResourceLine("").kind == ResourceUpdate::None, "an empty line is nothing");
    check(readResourceLine("progress installer x y").kind == ResourceUpdate::None, "a malformed line is nothing");
    check(readResourceLine("progress unknown 1 2").kind == ResourceUpdate::None, "an unknown step is nothing");

    // Lenses are ready when Snap's files are there, and, in a build that tracks
    // faces, the face model too: a model that failed to download is offered again.
    QTemporaryDir temporary;
    const QString core = temporary.filePath("CoreResources.bundle"), model = temporary.filePath("model.dat");
    check(!lensResourcesReady(core, model, true), "nothing there, not ready");
    QDir().mkpath(core + "/scenarium");
    check(!lensResourcesReady(core, model, true), "without the face model, not ready where faces are tracked");
    check(lensResourcesReady(core, model, false), "but ready where they are not");
    QFile file(model);
    check(file.open(QIODevice::WriteOnly) && file.write("x") == 1, "a model file is made");
    file.close();
    check(lensResourcesReady(core, model, true), "with both, ready");

    if (failures)
        return 1;
    printf("resource fetch tests passed\n");
    return 0;
}
