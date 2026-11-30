// Compares GPU post-effect passes with the verified CPU implementations.
// usage: gpupass-test <lens archive> <CoreResources.bundle/scenarium> [output directory]
#include "colorlut.h"
#include "lensarchive.h"
#include "facemesh.h"
#include "lensmaterial.h"

#include <QFile>
#include <QGuiApplication>
#include <cmath>

struct Difference { double mean; int max; };
static Difference compare(const QImage &a, const QImage &b)
{
    double sum = 0;
    int max = 0;
    for (int y = 0; y < a.height(); ++y) {
        const uchar *p = a.constScanLine(y), *q = b.constScanLine(y);
        for (int x = 0; x < a.width() * 4; ++x) {
            if (x % 4 == 3)
                continue;
            const int d = std::abs(int(p[x]) - int(q[x]));
            sum += d;
            max = std::max(max, d);
        }
    }
    return {sum / (a.width() * a.height() * 3.0), max};
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    QGuiApplication app(argc, argv);
    if (argc < 3) {
        fprintf(stderr, "usage: gpupass-test <lens archive> <scenarium directory> [output directory]\n");
        return 2;
    }
    QFile file(argv[1]);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Could not read the archive");
    const QByteArray zip = file.readAll();

    QList<LensPostEffect> effects;
    QString error;
    if (!resolvePostEffects(zip, effects, error))
        qFatal("Post effects: %s", qPrintable(error));
    GpuPassRunner runner;
    if (!runner.init(argv[2], error))
        qFatal("Runner: %s", qPrintable(error));
    printf("renderer: %s%s\n", qPrintable(runner.renderer()), runner.software() ? " (software)" : "");
    for (const auto &effect : effects) {
        if (effect.problem.isEmpty())
            printf("post effect order %d: %s on \"%s\", %d pass(es), blend %d\n", effect.renderOrder,
                   qPrintable(effect.material), qPrintable(effect.object), int(effect.passes.size()),
                   effect.passes.isEmpty() ? -1 : effect.passes.first().blendMode);
        else
            printf("post effect order %d: %s on \"%s\" unresolved: %s\n", effect.renderOrder,
                   qPrintable(effect.material), qPrintable(effect.object), qPrintable(effect.problem));
    }

    // A frame that covers the color cube: red across, green down, blue in 8 vertical bands.
    QImage frame(640, 360, QImage::Format_RGBA8888);
    for (int y = 0; y < frame.height(); ++y) {
        uchar *row = frame.scanLine(y);
        for (int x = 0; x < frame.width(); ++x) {
            row[x * 4] = uchar((x % 80) * 255 / 79);
            row[x * 4 + 1] = uchar(y * 255 / (frame.height() - 1));
            row[x * 4 + 2] = uchar((x / 80) * 255 / 7);
            row[x * 4 + 3] = 255;
        }
    }

    int failures = 0;
    const LensPostEffect *lookup = nullptr;
    for (const auto &effect : effects)
        for (const auto &pass : effect.passes)
            if (pass.label.contains("lookup"))
                lookup = &effect;
    if (!lookup)
        qFatal("The archive has no enabled lookup post effect");

    const QImage gpu = runner.runPostEffects(frame, lookup->passes, 0, error);
    if (gpu.isNull())
        qFatal("Lookup pass: %s", qPrintable(error));
    ColorLut lut;
    LensSettings settings;
    if (!lut.loadArchive(argv[1], error, &settings))
        qFatal("CPU lookup: %s", qPrintable(error));
    QImage cpu = frame.copy();
    lut.apply(cpu, 1);
    const auto lookupDifference = compare(gpu, cpu);
    const auto changed = compare(cpu, frame);
    printf("lookup pass: GPU vs CPU mean %.3f max %d (CPU vs input mean %.3f)\n", lookupDifference.mean,
           lookupDifference.max, changed.mean);
    for (const auto &name : runner.unsetUniforms())
        printf("  unset uniform: %s\n", qPrintable(name));
    if (lookupDifference.mean > 1.0 || lookupDifference.max > 6 || changed.mean < 2) {
        fprintf(stderr, "FAIL: lookup pass differs from the CPU lookup\n");
        ++failures;
    }
    // Optional second check: the vignette runs the general-purpose uber shader with Multiply blending.
    const LensPostEffect *vignette = nullptr;
    for (const auto &effect : effects)
        if (effect.problem.isEmpty() && effect.material.contains("Vignette"))
            vignette = &effect;
    QImage vignetteGpu, vignetteCpu;
    if (vignette && !settings.vignetteGain.isNull()) {
        vignetteGpu = runner.runPostEffects(frame, vignette->passes, 0, error);
        if (vignetteGpu.isNull())
            qFatal("Vignette pass: %s", qPrintable(error));
        vignetteCpu = frame.copy();
        // Same scaling the CPU renderer applies to the 64x64 gain map.
        applyVignette(vignetteCpu, settings.vignetteGain.scaled(frame.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                       .convertToFormat(QImage::Format_Grayscale8));
        const auto difference = compare(vignetteGpu, vignetteCpu);
        const auto effectSize = compare(vignetteCpu, frame);
        printf("vignette pass: GPU vs CPU mean %.3f max %d (CPU vs input mean %.3f)\n", difference.mean,
               difference.max, effectSize.mean);
        for (const auto &name : runner.unsetUniforms())
            printf("  unset uniform: %s\n", qPrintable(name));
        if (difference.mean > 1.0 || difference.max > 6 || effectSize.mean < 0.5) {
            fprintf(stderr, "FAIL: vignette pass differs from the CPU vignette\n");
            ++failures;
        }
        // Third check: the whole frame in render plan order. Each camera draws its
        // post effects into its own render target, so the result only matches
        // when targets start from the right contents and chain into the output.
        LensDrawList draws;
        if (!resolveLensDraws(zip, draws, error) || !runner.beginFrame(frame, draws.plan.targets, error))
            qFatal("Render plan: %s", qPrintable(error));
        int planned = 0;
        for (const auto &step : draws.plan.cameras) {
            printf("camera order %lld \"%s\" -> %s%s\n", static_cast<long long>(step.renderOrder), qPrintable(step.object),
                   qPrintable(step.target), step.target == draws.plan.output ? " (output)" : "");
            if (!runner.selectTarget(step.target, step.startsTarget ? &step.start : nullptr, error))
                qFatal("Render target: %s", qPrintable(error));
            for (const auto &visual : step.visuals)
                for (const auto &effect : draws.postEffects.value(visual.component))
                    if (effect.problem.isEmpty() && runner.drawPostEffect(effect.passes, 0, error))
                        ++planned;
        }
        const QImage planGpu = runner.endFrame(draws.plan.output, error);
        if (planGpu.isNull())
            qFatal("Render plan frame: %s", qPrintable(error));
        QImage planCpu = cpu.copy();
        applyVignette(planCpu, settings.vignetteGain.scaled(frame.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                   .convertToFormat(QImage::Format_Grayscale8));
        const auto planDifference = compare(planGpu, planCpu);
        printf("render plan (%d post effects over %d cameras): GPU vs CPU lookup then vignette mean %.3f max %d\n",
               planned, int(draws.plan.cameras.size()), planDifference.mean, planDifference.max);
        if (planned != 2 || planDifference.mean > 1.0 || planDifference.max > 6) {
            fprintf(stderr, "FAIL: render plan output differs from the CPU lookup and vignette\n");
            ++failures;
        }
        if (argc > 3) {
            planGpu.save(QString::fromLocal8Bit(argv[3]) + "/gpupass-plan-gpu.png");
            planCpu.save(QString::fromLocal8Bit(argv[3]) + "/gpupass-plan-cpu.png");
        }
        // Render targets across frames: with keepTargets a target still holds the
        // previous frame's drawing, and a quad drawn through an Image mesh covers
        // only its rectangle.
        LensTargetStart fromCamera, fromFirst;
        fromCamera.kind = LensTargetStart::Kind::Camera;
        fromFirst.kind = LensTargetStart::Kind::Target;
        fromFirst.target = "first";
        const QStringList pair{"first", "second"};
        if (!runner.beginFrame(frame, pair, error) || !runner.selectTarget("first", &fromCamera, error) ||
            !runner.drawPostEffect(vignette->passes, 0, error))
            qFatal("Kept targets, first frame: %s", qPrintable(error));
        const QImage firstFrame = runner.endFrame("first", error, true);
        if (firstFrame.isNull() || !runner.beginFrame(frame, pair, error) || !runner.selectTarget("second", &fromFirst, error))
            qFatal("Kept targets, second frame: %s", qPrintable(error));
        const QImage carried = runner.endFrame("second", error);
        if (carried.isNull() || !runner.beginFrame(frame, pair, error) || !runner.selectTarget("second", &fromFirst, error))
            qFatal("Released targets: %s", qPrintable(error));
        const QImage released = runner.endFrame("second", error);
        const auto carriedDifference = compare(carried, firstFrame), releasedDifference = compare(released, firstFrame);
        printf("kept targets: next frame vs previous mean %.3f; after release mean %.3f\n", carriedDifference.mean,
               releasedDifference.mean);
        if (carriedDifference.max != 0 || releasedDifference.mean < 1.0) {
            fprintf(stderr, "FAIL: render targets did not persist only when kept\n");
            ++failures;
        }
        LensImageEffect image;
        image.rect = screenTransformRect(QRectF(QPointF(-1, -1), QPointF(1, 1)), 0, 1, -1, 1); // right half
        if (!runner.beginFrame(frame, pair, error) || !runner.selectTarget("first", &fromCamera, error) ||
            !runner.drawMesh(vignette->passes, imageMesh(image), 0, error))
            qFatal("Image mesh: %s", qPrintable(error));
        const QImage half = runner.endFrame("first", error);
        const int middle = frame.width() / 2;
        const auto leftDifference = compare(half.copy(0, 0, middle, frame.height()), frame.copy(0, 0, middle, frame.height()));
        const auto rightDifference =
            compare(half.copy(middle, 0, middle, frame.height()), frame.copy(middle, 0, middle, frame.height()));
        printf("image mesh on the right half: left vs input max %d, right vs input mean %.3f\n", leftDifference.max,
               rightDifference.mean);
        if (leftDifference.max > 1 || rightDifference.mean < 0.25) {
            fprintf(stderr, "FAIL: the image mesh did not draw only inside its rectangle\n");
            ++failures;
        }
        // Sprite texture modes: a tall texture covering a wide rectangle overflows it
        // top and bottom (mode 1) or is fitted inside it (mode 0).
        LensImageEffect sprite;
        sprite.rect = QRectF(QPointF(-1, -1), QPointF(1, 1));
        sprite.textureSize = QSize(100, 200);
        const auto corner = [&](int mode) {
            sprite.textureStretch = mode;
            const GpuMesh quadMesh = imageMesh(sprite, QSize(400, 200));
            return QPointF(quadMesh.positions[2], quadMesh.positions[5]); // right edge, top edge
        };
        // Mode 5 keeps the rectangle and shows the middle of the texture in its own shape:
        // a frame-shaped texture (no size of its own) in the upper half of the frame.
        LensImageEffect upper;
        upper.rect = QRectF(QPointF(-1, 0), QPointF(1, 1));
        upper.textureStretch = 5;
        const GpuMesh cut = imageMesh(upper, QSize(400, 200));
        if (cut.positions != QList<float>{-1, 0, 1, 0, -1, 1, 1, 1} || cut.texture0 != QList<float>{0, 0.25f, 1, 0.25f, 0, 0.75f, 1, 0.75f}) {
            fprintf(stderr, "FAIL: a cut-off texture keeps its rectangle and shows its middle band\n");
            ++failures;
        }
        const QPointF covered = corner(1), fitted = corner(0), stretched = corner(2);
        if (covered != QPointF(1, 4) || fitted != QPointF(0.25, 1) || stretched != QPointF(1, 1)) {
            fprintf(stderr, "FAIL: sprite texture stretch rectangles (%g %g, %g %g, %g %g)\n", covered.x(), covered.y(),
                    fitted.x(), fitted.y(), stretched.x(), stretched.y());
            ++failures;
        }
        // A masked camera keeps its drawing only where the mask is set.
        QImage rightMask(frame.size(), QImage::Format_RGB32);
        rightMask.fill(Qt::black);
        for (int y = 0; y < rightMask.height(); ++y)
            for (int x = middle; x < rightMask.width(); ++x)
                rightMask.setPixel(x, y, qRgb(255, 255, 255));
        QImage maskedHalves[2];
        for (int inverted = 0; inverted < 2; ++inverted) {
            if (!runner.beginFrame(frame, pair, error) || !runner.selectTarget("first", &fromCamera, error) ||
                !runner.beginMask(error) || !runner.drawPostEffect(vignette->passes, 0, error) ||
                !runner.endMask(rightMask, inverted == 1, error))
                qFatal("Camera mask: %s", qPrintable(error));
            maskedHalves[inverted] = runner.endFrame("first", error);
        }
        const auto keptLeft = compare(maskedHalves[0].copy(0, 0, middle, frame.height()), frame.copy(0, 0, middle, frame.height()));
        const auto drawnRight = compare(maskedHalves[0].copy(middle, 0, middle, frame.height()),
                                        vignetteGpu.copy(middle, 0, middle, frame.height()));
        const auto invertedLeft = compare(maskedHalves[1].copy(0, 0, middle, frame.height()),
                                          vignetteGpu.copy(0, 0, middle, frame.height()));
        printf("camera mask: outside vs input max %d, inside vs unmasked max %d, inverted inside vs unmasked max %d\n",
               keptLeft.max, drawnRight.max, invertedLeft.max);
        if (keptLeft.max > 0 || drawnRight.max > 0 || invertedLeft.max > 0) {
            fprintf(stderr, "FAIL: the camera mask did not limit drawing to its area\n");
            ++failures;
        }
    } else {
        printf("vignette pass: not present in this archive, skipped\n");
    }
    // Fourth check: face effects over the tracked face mesh, against the CPU
    // face layers. The face is synthetic: the first effect's mask coordinates
    // placed in the middle of the frame, so no tracker is needed.
    LensDrawList faceDraws;
    if (!resolveLensDraws(zip, faceDraws, error))
        qFatal("Face effects: %s", qPrintable(error));
    QList<Triangle> triangles, mouthTriangles;
    const QString landmarks = QString::fromLocal8Bit(argv[2]) + "/../Landmarks/";
    if (!readFaceTriangles(landmarks + "triangulation.txt", triangles) ||
        !readFaceTriangles(landmarks + "triangulation_with_mouth.txt", mouthTriangles))
        qFatal("Could not read the face triangle lists next to %s", argv[2]);
    QList<LensFaceEffect> faceEffects;
    for (const auto &list : std::as_const(faceDraws.faceEffects))
        for (const auto &effect : list)
            if (effect.faceIndex == 0)
                faceEffects.append(effect);
    std::sort(faceEffects.begin(), faceEffects.end(),
              [](const LensFaceEffect &a, const LensFaceEffect &b) { return a.renderOrder < b.renderOrder; });
    FacePoints face{};
    for (const auto &effect : std::as_const(faceEffects)) {
        if (!effect.problem.isEmpty())
            continue;
        for (size_t i = 0; i < face.size(); ++i)
            face[i] = QPointF((0.25 + 0.5 * effect.maskCoords[i].x()) * frame.width(),
                              (0.05 + 0.9 * effect.maskCoords[i].y()) * frame.height());
        break;
    }
    LensTargetStart fromCamera;
    fromCamera.kind = LensTargetStart::Kind::Camera;
    for (const auto &effect : std::as_const(faceEffects)) {
        const FaceLayer *layer = nullptr;
        for (const auto &candidate : std::as_const(settings.faceLayers))
            if (candidate.faceIndex == 0 && candidate.order == effect.renderOrder)
                layer = &candidate;
        if (!effect.problem.isEmpty()) {
            printf("face effect order %d %s \"%s\" unresolved: %s\n", effect.renderOrder, qPrintable(effect.type),
                   qPrintable(effect.object), qPrintable(effect.problem));
            continue;
        }
        const auto &list = effect.drawMouth ? mouthTriangles : triangles;
        const QString target = QStringLiteral("face");
        if (!runner.beginFrame(frame, {target}, error) || !runner.selectTarget(target, &fromCamera, error))
            qFatal("Face frame: %s", qPrintable(error));
        const bool drawn = runner.drawMesh(effect.passes, faceMesh(effect, {face}, list, frame.size()), 0, error);
        const QString drawError = error;
        const QStringList unset = runner.unsetUniforms();
        const QImage faceGpu = runner.endFrame(target, error);
        if (!drawn || faceGpu.isNull()) {
            printf("face effect order %d %s \"%s\" not drawn: %s\n", effect.renderOrder, qPrintable(effect.type),
                   qPrintable(effect.object), qPrintable(drawn ? error : drawError));
            ++failures;
            continue;
        }
        for (const auto &name : unset)
            printf("  unset uniform: %s\n", qPrintable(name));
        if (argc > 3)
            faceGpu.save(QStringLiteral("%1/gpupass-face-%2-gpu.png").arg(QString::fromLocal8Bit(argv[3])).arg(effect.renderOrder));
        if (!layer) {
            printf("face effect order %d %s \"%s\": drawn, no CPU layer (GPU vs input mean %.3f)\n", effect.renderOrder,
                   qPrintable(effect.type), qPrintable(effect.object), compare(faceGpu, frame).mean);
            continue;
        }
        QImage faceCpu = frame.copy();
        drawFaceLayer(faceCpu, face, *layer, list, frame);
        if (argc > 3)
            faceCpu.save(QStringLiteral("%1/gpupass-face-%2-cpu.png").arg(QString::fromLocal8Bit(argv[3])).arg(effect.renderOrder));
        const auto difference = compare(faceGpu, faceCpu);
        printf("face effect order %d %s \"%s\": GPU vs CPU mean %.3f max %d (CPU vs input mean %.3f)\n",
               effect.renderOrder, qPrintable(effect.type), qPrintable(effect.object), difference.mean, difference.max,
               compare(faceCpu, frame).mean);
        // The archived retouch shader adds random grain that the CPU version leaves out.
        const bool retouch = effect.type == "Component.RetouchVisual";
        if (difference.mean > (retouch ? 2.0 : 0.5) || difference.max > (retouch ? 12 : 6)) {
            fprintf(stderr, "FAIL: face effect order %d differs from the CPU face layer\n", effect.renderOrder);
            ++failures;
        }
    }
    if (argc > 3) {
        const QString directory = QString::fromLocal8Bit(argv[3]);
        frame.save(directory + "/gpupass-input.png");
        gpu.save(directory + "/gpupass-lookup-gpu.png");
        cpu.save(directory + "/gpupass-lookup-cpu.png");
        if (!vignetteGpu.isNull()) {
            vignetteGpu.save(directory + "/gpupass-vignette-gpu.png");
            vignetteCpu.save(directory + "/gpupass-vignette-cpu.png");
        }
    }
    return failures ? 1 : 0;
}
