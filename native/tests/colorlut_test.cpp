#include <zstd.h>
#include <QtEndian>
#include "lensarchive.h"
#include "colorlut.h"
#include "lensarchive.h"
#include "scenerecords.h"
#include <QJsonArray>
#include <QtEndian>

#include <QCoreApplication>
#include <QTemporaryDir>
#include <cmath>

void checkWarpReferences(FaceWarpSettings settings);

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QByteArray scene(76, 0);
    qToLittleEndian<quint32>(2, scene.data());
    const QByteArrayList strings = {
        "Files/Renamed/pass0/lookup.glsl", "Resources/Textures/len-91622_lookup.png", "Files/grade.png"
    };
    qToLittleEndian<quint32>(strings.size(), scene.data() + 72);
    for (const auto &text : strings) {
        char length[4];
        qToLittleEndian<quint32>(text.size(), length);
        scene.append(length, sizeof length);
        scene.append(text);
    }
    // A table with plausible filenames alone must never select a render pass.
    QByteArray shader, texture;
    if (resolveLookupPass(scene, shader, texture))
        qFatal("Resolved filenames without an object graph");
    const auto append32 = [&](quint32 word) {
        char bytes[4];
        qToLittleEndian(word, bytes);
        scene.append(bytes, 4);
    };
    scene.append("\x0e\x00", 2);
    append32(0);
    append32(0);
    scene.append("\x18\x00", 2);
    append32(2);
    append32(4);
    append32(3);
    scene.append(QByteArray(4, 0)); // Nested and root terminators.
    qToLittleEndian<quint32>(scene.size(), scene.data() + 4);
    QString decodeError;
    const auto decoded = decodeSceneRecords(scene, decodeError);
    const auto nested = decoded["records"].toArray().first().toObject()["children"].toArray();
    if (nested.first().toObject()["value"].toString() != strings.last())
        qFatal("Failed to decode nested string reference");
    scene.chop(2);
    qToLittleEndian<quint32>(scene.size(), scene.data() + 4);
    if (!decodeSceneRecords(scene, decodeError).isEmpty())
        qFatal("Accepted missing root terminator");
    QImage corner(2, 2, QImage::Format_RGB32);
    corner.fill(Qt::white);
    corner.setPixelColor(0, 0, Qt::black);
    QImage square(4, 4, QImage::Format_RGBA8888);
    square.fill(QColor(200, 100, 60, 80));
    applyVignette(square, vignetteGain(corner, 1));
    if (square.pixelColor(0, 0) != QColor(0, 0, 0, 80) ||
        square.pixelColor(3, 3) != square.pixelColor(0, 0) ||
        square.pixelColor(1, 1) != QColor(200, 100, 60, 80))
        qFatal("Mirrored vignette sampling or alpha preservation failed");
    QImage video(256, 32, QImage::Format_RGBA8888);
    for (int y = 0; y < video.height(); ++y)
        for (int x = 0; x < video.width(); ++x)
            video.setPixelColor(x, y, QColor(x, x, x, 127));
    applyVideoPass(video, {VideoPass::Kind::AnalogTv, 2, 1.5f});
    const auto fringe = video.pixelColor(15, 15);
    if (!(fringe.red() > fringe.blue() && fringe.green() < fringe.blue()) || fringe.alpha() != 127)
        qFatal("Analog TV did not offset red and green in opposite directions");
    video.fill(QColor(120, 100, 80, 127));
    applyVideoPass(video, {VideoPass::Kind::Vhs, 6, 2});
    const auto saturated = video.pixelColor(15, 15);
    if (saturated != QColor(153, 93, 33, 127))
        qFatal("Unexpected VHS saturation result: %s", qPrintable(saturated.name()));
    if (argc == 4) {
        ColorLut ravenous;
        LensSettings settings;
        QString error;
        if (!ravenous.loadArchive(argv[3], error, &settings))
            qFatal("Ravenous failed to load: %s", qPrintable(error));
        using Blend = FaceLayer::Blend;
        if (settings.lookupOrder != 1 || settings.faceLayers.size() != 3 ||
            settings.faceLayers[0].blend != Blend::Retouch || settings.faceLayers[1].blend != Blend::SoftLight ||
            settings.faceLayers[2].blend != Blend::Hue || settings.faceWarps.liquify.size() != 4)
            qFatal("Ravenous scene effects were not resolved");
        if (settings.videoPasses.size() != 2 ||
            settings.videoPasses[0].kind != VideoPass::Kind::AnalogTv || settings.videoPasses[0].order != 2 ||
            settings.videoPasses[1].kind != VideoPass::Kind::Vhs || settings.videoPasses[1].order != 6)
            qFatal("Ravenous video passes were not resolved in scene order");
        if (settings.eyeMeshes.size() != 4)
            qFatal("Expected both Ravenous eye meshes on both face slots");
        if (settings.faceProjections.size() != 4)
            qFatal("Expected mouth and eyeshadow projections on both face slots");
        for (int i = 0; i < settings.faceProjections.size(); ++i) {
            const auto &projection = settings.faceProjections[i];
            const auto kind = i < 2 ? FaceProjection::Kind::Mouth : FaceProjection::Kind::Eyeshadow;
            if (projection.faceIndex != i % 2 || projection.kind != kind || projection.order != (i < 2 ? 5 : 7))
                qFatal("Ravenous projected face mesh binding changed");
        }
        for (int i = 0; i < settings.eyeMeshes.size(); ++i) {
            const auto &eye = settings.eyeMeshes[i];
            if (eye.faceIndex != i / 2 || eye.corner != 36 + 6 * (i % 2) ||
                eye.order != 5 || eye.vertices.size() != 407 || eye.indices.size() != 2160)
                qFatal("Ravenous eye mesh layout or binding changed");
        }
        QImage eyeFrame(64, 32, QImage::Format_RGBA8888);
        eyeFrame.fill(Qt::black);
        FacePoints eyes{};
        eyes[36] = {8, 16}; eyes[37] = {21, 8}; eyes[38] = {41, 8};
        eyes[39] = {54, 16}; eyes[40] = {41, 24}; eyes[41] = {21, 24};
        drawEyeMesh(eyeFrame, eyes, settings.eyeMeshes.first());
        if (eyeFrame.pixelColor(30, 15) == QColor(Qt::black) ||
            eyeFrame.pixelColor(9, 9) != QColor(Qt::black))
            qFatal("Ravenous eye did not render inside its tracked eyelid");
        const QStringList names = { "Default", "brandywine", "blue and yellow", "savmav2", "pink and teal", "savmav1" };
        if (settings.looks.size() != names.size() || !settings.looks.first().lookup.isEmpty())
            qFatal("Ravenous tap effects did not resolve");
        for (int i = 0; i < names.size(); ++i) {
            ColorLut grade;
            if (settings.looks[i].name != names[i] || (i > 0 && !grade.loadArchivedTexture(settings.looks[i].lookup)))
                qFatal("Could not load a Ravenous look in tap order");
        }
        QImage pixel(1, 1, QImage::Format_RGBA8888);
        pixel.fill(QColor(231, 85, 44));
        ravenous.apply(pixel, 1);
        const auto gray = pixel.pixelColor(0, 0);
        if (gray.red() != gray.green() || gray.green() != gray.blue() || gray.red() < 1 || gray.red() > 254)
            qFatal("Ravenous lookup did not convert the sample to grayscale");
    }
    if (argc >= 3) {
        ColorLut archived, standalone;
        QString message;
        LensSettings settings;
        QTemporaryDir reference;
        const QString referencePath = reference.filePath("texture.png");
        if (!QImage(argv[2]).flipped(Qt::Vertical).save(referencePath) ||
            !archived.loadArchive(argv[1], message, &settings) || !standalone.load(referencePath))
            qFatal("Integration fixture failed to load: %s", qPrintable(message));
        if (settings.faceLayers.size() != 10 || settings.headMeshes.size() != 6)
            qFatal("Expected five face effects and three animated meshes per face slot");
        for (int face = 0; face < 2; ++face) {
            const auto &controls = settings.faceWarps.stretch[face];
            const auto noseTip = std::find_if(controls.begin(), controls.end(),
                [](const auto &c) { return c.landmark == 30; });
            if (controls.size() != 46 || noseTip == controls.end() ||
                std::abs(noseTip->delta.y() - 0.0068749) > 0.00001)
                qFatal("Invalid face stretch topology or feature intensities");
            using Anchor = LiquifyPoint::Anchor;
            QList<Anchor> anchors;
            for (const auto &point : settings.faceWarps.liquify) {
                if (point.faceIndex != face)
                    continue;
                anchors.append(point.anchor);
                const bool eye = point.anchor == Anchor::LeftEye || point.anchor == Anchor::RightEye;
                const bool nose = point.anchor == Anchor::Nose;
                if (std::abs(point.radius - (eye ? 1.1 : nose ? 3 : 2)) > 0.0001 ||
                    std::abs(point.coefficient - (eye ? 1.05 : nose ? 0.95 : 1.1)) > 0.0001)
                    qFatal("Incorrect serialized warp parameters");
            }
            if (anchors.size() != 4 || !anchors.contains(Anchor::LeftEye) || !anchors.contains(Anchor::RightEye)
                || !anchors.contains(Anchor::Nose) || !anchors.contains(Anchor::Mouth))
                qFatal("Incorrect liquify attachments for face slot");
            QList<int> orders;
            for (const auto &layer : settings.faceLayers)
                if (layer.faceIndex == face)
                    orders.append(layer.order);
            if (orders != QList<int>{1,2,3,4,5})
                qFatal("Face slot or pass order mismatch");
        }
        checkWarpReferences(settings.faceWarps);
        FacePoints points{};
        points[36] = {70,75}; points[39] = {88,75};
        points[42] = {132,75}; points[45] = {150,75}; points[66] = {110,135};
        points[28] = points[29] = points[30] = {110,90};
        QImage backdrop(240,160,QImage::Format_RGBA8888);
        backdrop.fill(Qt::white);
        auto pose0 = backdrop, pose1 = backdrop, noFace = backdrop;
        drawHeadMeshes(noFace,{},settings.headMeshes,0);
        drawHeadMeshes(pose0,{points},settings.headMeshes,0);
        drawHeadMeshes(pose1,{points},settings.headMeshes,0.25);
        if (noFace != backdrop || pose0 == backdrop || pose0 == pose1 ||
            pose0.pixelColor(0,0) != backdrop.pixelColor(0,0))
            qFatal("Head binding, skeletal animation or raster coverage mismatch");
        QImage pixels(256, 16, QImage::Format_RGBA8888);
        for (int y = 0; y < pixels.height(); ++y)
            for (int x = 0; x < pixels.width(); ++x)
                pixels.setPixelColor(x, y, QColor(x, y * 17, 255 - x));
        QImage expected = pixels;
        archived.apply(pixels, 1);
        standalone.apply(expected, 1);
        if (pixels != expected)
            qFatal("Archived render differed from standalone texture render");
        if (std::abs(settings.retouch.intensity - 0.8) > 0.00001 || settings.retouch.blurSize != QSize(90, 160))
            qFatal("Incorrect archived retouch settings");
        QImage quadrants(640, 360, QImage::Format_RGBA8888);
        quadrants.fill(Qt::black);
        for (int y = 0; y < 360; ++y) {
            for (int x = 80; x < 560; ++x) {
                const int gray = y < 180 ? (x < 320 ? 54 : 129) : (x < 320 ? 203 : 240);
                quadrants.setPixelColor(x, y, QColor(gray, gray, gray));
            }
        }
        applyRetouch(quadrants, settings.retouch.intensity, settings.retouch.blurSize);
        archived.apply(quadrants, 1);
        // Snap Camera 1.21.0 output, same synthetic input after 30 active Lens frames.
        const struct { int x, y, r, g, b; } samples[] = {
            {260,130,71,69,65}, {380,130,140,132,125}, {260,230,190,188,187}, {380,230,212,211,211},
            {317,130,74,72,68}, {322,130,135,127,121}, {260,178,75,73,68}, {260,182,185,183,182}
        };
        for (const auto &sample : samples) {
            const auto actual = quadrants.pixelColor(sample.x, sample.y);
            if (std::abs(actual.red() - sample.r) > 3 || std::abs(actual.green() - sample.g) > 3 ||
                std::abs(actual.blue() - sample.b) > 3)
                qFatal("Reference mismatch at (%d, %d)", sample.x, sample.y);
        }

        QImage chart(640, 480, QImage::Format_RGBA8888);
        for (int y = 0; y < chart.height(); ++y)
            for (int x = 0; x < chart.width(); ++x) {
                const int gray = y < 144 ? (x < 160 ? 38 : 143) : (x < 160 ? 113 : 218);
                chart.setPixelColor(x, y, QColor(gray, gray, gray));
            }
        auto cropped = prepareCameraFrame(chart, QSize(640, 360), true);
        if (cropped.pixelColor(159, 83).red() != 38 || cropped.pixelColor(160, 84).red() != 218)
            qFatal("Archive camera framing lost the reference edge locations");
        applyRetouch(cropped, settings.retouch.intensity, settings.retouch.blurSize);
        archived.apply(cropped, 1);
        applyVignette(cropped, settings.vignetteGain.scaled(cropped.size(), Qt::IgnoreAspectRatio,
                      Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8));
        const struct { int x, y, r, g, b; } vignetteSamples[] = {
            {0, 0, 46, 47, 44}, {639, 0, 132, 126, 121}, {0, 359, 112, 105, 100},
            {639, 359, 175, 174, 173}, {320, 180, 199, 198, 197}, {160, 100, 194, 193, 192}
        };
        for (const auto &sample : vignetteSamples) {
            const auto actual = cropped.pixelColor(sample.x, sample.y);
            if (std::abs(actual.red() - sample.r) > 3 || std::abs(actual.green() - sample.g) > 3 ||
                std::abs(actual.blue() - sample.b) > 3)
                qFatal("Vignette reference mismatch at (%d, %d)", sample.x, sample.y);
        }
    }

    QTemporaryDir directory;
    const QString path = directory.filePath("lookup.png");

    // A linear transform has a known result even between all eight lattice points.
    QImage lookup(256, 16, QImage::Format_RGBA8888);
    for (int blue = 0; blue < 16; ++blue)
        for (int green = 0; green < 16; ++green)
            for (int red = 0; red < 16; ++red)
                lookup.setPixelColor(blue * 16 + red, green,
                                     QColor(blue * 17, 255 - red * 17, green * 17));

    ColorLut lut;
    if (lut.load(path) || !lookup.save(path) || !lut.load(path))
        qFatal("LUT load failed");

    QImage frame(3, 1, QImage::Format_RGBA8888);
    frame.setPixelColor(0, 0, QColor(20, 73, 201, 100));
    frame.setPixelColor(1, 0, QColor(255, 0, 255, 255));
    frame.setPixelColor(2, 0, QColor(0, 255, 0, 255));
    const QImage original = frame;
    lut.apply(frame, 0);
    if (frame != original)
        qFatal("Zero intensity changed the frame");
    lut.apply(frame, 0.5f);
    const auto mixed = frame.pixelColor(0, 0);
    if (std::abs(mixed.red() - 111) > 1 || std::abs(mixed.green() - 154) > 1 ||
        mixed.blue() != 137 || mixed.alpha() != 100)
        qFatal("Intensity blend or alpha preservation failed");

    frame = original;
    lut.apply(frame, 1);
    if (frame.pixelColor(0, 0) != QColor(201, 235, 73, 100) ||
        frame.pixelColor(1, 0) != QColor(255, 0, 0, 255) ||
        frame.pixelColor(2, 0) != QColor(0, 255, 255, 255))
        qFatal("Lookup interpolation or boundary sampling failed");

    QImage mask(3, 1, QImage::Format_RGBA8888);
    mask.setPixelColor(0, 0, QColor(0, 255, 255, 255));
    mask.setPixelColor(1, 0, QColor(128, 0, 0, 255));
    mask.setPixelColor(2, 0, QColor(255, 0, 0, 0));
    const auto maskPath = directory.filePath("mask.png");
    if (!mask.save(maskPath) || !lut.loadMask(maskPath, original.size()))
        qFatal("Mask load failed");
    frame = original;
    lut.apply(frame, 1);
    if (frame.pixelColor(0, 0) != original.pixelColor(0, 0) ||
        frame.pixelColor(1, 0) != QColor(255, 0, 127, 255) ||
        frame.pixelColor(2, 0) != QColor(0, 255, 255, 255))
        qFatal("Mask did not modulate by red alone");

    QString error;
    if (lut.loadArchive(maskPath, error) || !error.contains("Unsupported"))
        qFatal("Incorrect archive was accepted");

    if (!frame.save(path) || lut.load(path))
        qFatal("Accepted an invalid texture size");

    // The older archive format: a table of files and one Zstandard frame.
    {
        const QByteArray first("first file"), second(5000, 'x');
        const QByteArray unpacked = first + second;
        QByteArray packed(qsizetype(ZSTD_compressBound(size_t(unpacked.size()))), Qt::Uninitialized);
        packed.resize(qsizetype(ZSTD_compress(packed.data(), size_t(packed.size()), unpacked.constData(), size_t(unpacked.size()), 3)));
        const auto word = [](quint32 value) {
            QByteArray bytes(4, 0);
            qToLittleEndian(value, bytes.data());
            return bytes;
        };
        const auto entry = [&](const QByteArray &name, quint32 size, quint32 offset) {
            return word(quint32(name.size())) + name + word(0) + word(size) + word(offset);
        };
        const QByteArray table = entry("/scene.scn", quint32(first.size()), 0) + entry("/Files/big.bin", quint32(second.size()), quint32(first.size()));
        const quint32 start = quint32(72 + table.size());
        const auto build = [&](quint32 count, const QByteArray &body) {
            return QByteArray("LZC\0", 4) + word(1) + word(count) + word(start) + word(1) + word(1) + word(quint32(unpacked.size())) +
                   word(quint32(packed.size())) + QByteArray(32, 0) + word(2) + word(quint32(table.size())) + table + word(1) +
                   word(quint32(packed.size())) + body;
        };
        const QByteArray lzc = build(2, packed);
        if (archiveMember(lzc, "scene.scn", 1024) != first || archiveMember(lzc, "/scene.scn", 1024) != first)
            qFatal("A member of the older archive format was not read");
        if (archiveMember(lzc, "Files/big.bin", 8192) != second)
            qFatal("The second member of the older archive format was not read");
        if (!archiveMember(lzc, "Files/big.bin", 100).isEmpty() || !archiveMember(lzc, "missing", 1024).isEmpty())
            qFatal("An oversized or missing member was returned");
        QByteArray damaged = packed;
        damaged[damaged.size() / 2] = char(damaged[damaged.size() / 2] ^ 0x55);
        damaged[4] = char(damaged[4] ^ 0x55);
        if (archiveMember(build(2, damaged), "scene.scn", 1024) == first && archiveMember(build(2, damaged), "Files/big.bin", 8192) == second)
            qFatal("Damaged packed data was accepted");
        if (!archiveMember(lzc.left(lzc.size() - 10), "scene.scn", 1024).isEmpty())
            qFatal("A cut archive was accepted");
    }
}
