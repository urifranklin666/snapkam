// Check effect discovery, and render any shader files passed on the command line.
#include "effectstage.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

static int failures = 0;
#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (false)

static void write(const QString &path, const char *text)
{
    QFile file(path);
    if (file.open(QIODevice::WriteOnly))
        file.write(text);
}

static void checkRendering(EffectStage &stage, const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        fprintf(stderr, "%s: %s\n", qPrintable(path), qPrintable(file.errorString()));
        ++failures;
        return;
    }

    QImage picture(320, 200, QImage::Format_RGBA8888);
    for (int y = 0; y < picture.height(); ++y) {
        for (int x = 0; x < picture.width(); ++x) {
            const int checker = ((x / 12 + y / 12) % 2) * 200;
            picture.setPixel(x, y, qRgb(x * 255 / (picture.width() - 1), y * 255 / (picture.height() - 1), checker));
        }
    }

    const QString source = QString::fromUtf8(file.readAll());
    stage.setLayers({{source, 0, 1.0f}});
    const QImage styled = stage.apply(picture, picture, 2.0);
    const QString problem = stage.problem();
    if (!problem.isEmpty()) {
        fprintf(stderr, "%s: %s\n", qPrintable(path), qPrintable(problem));
        ++failures;
        return;
    }
    fprintf(stdout, "Checking %s\n", qPrintable(path));
    CHECK(styled.size() == picture.size());
    CHECK(styled != picture);
    stage.setLayers({{source, 0, 0.0f}});
    CHECK(stage.apply(picture, picture, 2.0) == picture);
}

int main(int argc, char **argv)
{
    CHECK(EffectStage::nameIn("// name: Prism Trails\nvec3 effect(vec2 uv) { return pic(uv); }", "x") == "Prism Trails");
    CHECK(EffectStage::nameIn("  //name:   Spaced  \n", "x") == "Spaced");
    CHECK(EffectStage::nameIn("vec3 effect(vec2 uv) { return pic(uv); }", "plain") == "plain");

    QTemporaryDir builtin, user;
    write(builtin.filePath("b-one.glsl"), "// name: Zebra\n");
    write(builtin.filePath("a-two.glsl"), "// name: apple\n");
    write(builtin.filePath("notes.txt"), "not an effect");
    write(user.filePath("mine.glsl"), "vec3 effect(vec2 uv) { return pic(uv); }\n");
    const QList<EffectInfo> found = EffectStage::list(builtin.path(), user.path());
    CHECK(found.size() == 3);
    if (found.size() == 3) {
        // Built-in ones first, by name whatever the case; the user's after, marked and with their own ids.
        CHECK(found[0].name == "apple" && found[0].id == "a-two" && !found[0].custom);
        CHECK(found[1].name == "Zebra" && !found[1].custom);
        CHECK(found[2].name == "mine" && found[2].id == "my-mine" && found[2].custom);
    }
    CHECK(EffectStage::list(builtin.path(), user.filePath("missing")).size() == 2);

    // The stage is off until an effect is chosen, and off again with an empty one.
    EffectStage stage;
    CHECK(!stage.active());
    stage.setLayers({{"vec3 effect(vec2 uv) { return pic(uv); }", 1, 0.5f}, {"", 0, 0.5f}});
    CHECK(stage.active());
    stage.setLayers({{"", 0, 0.5f}});
    CHECK(!stage.active());
    stage.setLayers({});
    CHECK(!stage.active());
    const QImage picture(8, 8, QImage::Format_RGB888);
    CHECK(stage.apply(picture, picture, 0).constBits() == picture.constBits());
    for (int i = 1; i < argc; ++i)
        checkRendering(stage, QString::fromLocal8Bit(argv[i]));
    return failures ? 1 : 0;
}
