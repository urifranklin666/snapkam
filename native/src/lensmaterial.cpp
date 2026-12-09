#include <functional>
#include "lensmaterial.h"
#include "lenstext.h"
#include "prefabrecords.h"
#include "lenshair.h"
#include "lensmesh.h"
#include <QQuaternion>

#include "lensanimation.h"
#include "lensarchive.h"
#include "sceneaccess.h"
#include "scenerecords.h"

#include <QBuffer>
#include <QDir>
#include <QMutex>
#include <QImageReader>
#include <QProcess>
#include <QTemporaryFile>
#include <QHash>
#include <QtEndian>
#include <algorithm>
#include <cmath>

using namespace scene;

namespace {
QMutex pickerMutex;
QHash<QString, QImage> pickerImages;
int pickerVersion = 0;
} // namespace

void setImagePickerImage(const QString &texture, const QImage &image)
{
    const QMutexLocker lock(&pickerMutex);
    if (image.isNull())
        pickerImages.remove(texture);
    else
        pickerImages.insert(texture, image);
    ++pickerVersion;
}

void clearImagePickerImages()
{
    const QMutexLocker lock(&pickerMutex);
    pickerImages.clear();
    ++pickerVersion;
}

int imagePickerVersion()
{
    const QMutexLocker lock(&pickerMutex);
    return pickerVersion;
}

QImage imagePickerImage(const QString &texture)
{
    const QMutexLocker lock(&pickerMutex);
    return pickerImages.value(texture).isNull() ? pickerImages.value(QString()) : pickerImages.value(texture);
}

namespace {

// "//system//shaders/uber.glsl" and "/Files/File1.png" both name archive members.
// Nested asset packs write a path such as "pack/uuid/../uuid/Files/File1.mesh",
// so "." and ".." are resolved here.
QByteArray memberName(const QString &path)
{
    QStringList parts;
    for (const QString &part : path.split('/', Qt::SkipEmptyParts)) {
        if (part == ".")
            continue;
        if (part == "..") {
            if (!parts.isEmpty())
                parts.removeLast();
            continue;
        }
        parts.append(part);
    }
    return parts.join('/').toUtf8();
}

// PVR version 3 container holding ETC2 RGB (22) or ETC2 RGBA (23), the only
// layouts found in the surveyed archives. The blocks are passed to the GPU as stored.
bool readPvr(const QByteArray &data, GpuTexture &texture)
{
    if (data.size() < 52 || qFromLittleEndian<quint32>(data.constData()) != 0x03525650)
        return false;
    const auto word = [&](int offset) { return qFromLittleEndian<quint32>(data.constData() + offset); };
    const quint64 format = qFromLittleEndian<quint64>(data.constData() + 8);
    const quint32 height = word(24), width = word(28), depth = word(32), surfaces = word(36), faces = word(40);
    const quint32 levels = word(44), metadata = word(48);
    if ((format != 22 && format != 23) || depth != 1 || surfaces != 1 || faces != 1 || levels < 1 || levels > 16 ||
        width < 1 || height < 1 || width > 8192 || height > 8192 || metadata > quint32(data.size() - 52))
        return false;
    texture.compressedAlpha = format == 23;
    texture.compressedSize = QSize(width, height);
    qsizetype offset = 52 + metadata;
    quint32 w = width, h = height;
    for (quint32 level = 0; level < levels; ++level) {
        const qsizetype bytes = qsizetype((w + 3) / 4) * ((h + 3) / 4) * (texture.compressedAlpha ? 16 : 8);
        if (bytes > data.size() - offset)
            return false;
        texture.compressedLevels.append(data.mid(offset, bytes));
        offset += bytes;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
    return true;
}

struct Assets {
    QHash<QString, QJsonArray> byUid;
    double time = 0; // seconds, for animated textures
    mutable bool animated = false; // set when an animated texture was resolved
    LensResolveCache *cache = nullptr;
    // Guide curves for wigs: by scene object UID, every SplineComponent curve on or below
    // that object, in the scene's world space as stored.
    QHash<QString, QList<QList<QVector3D>>> hairGuides;
    QHash<QString, QMatrix4x4> hairGuideRoots; // the same objects' own world matrices
    QHash<QString, QMatrix4x4> restWorlds;     // every scene object's world matrix as the scene stores it, by UID
    QHash<QString, QString> componentObjects;  // hair collider components' objects, by component UID
    QSet<QString> placedObjects;               // objects that tracking or the like places, themselves or from above, by UID
    QHash<QString, QJsonArray> hairColliders;  // and the components themselves
    QHash<QString, QVector3D> hairGravity;     // what scripts set, by HairVisual component UID
    QHash<QString, std::shared_ptr<GpuMesh3D>> scriptMeshes; // meshes scripts built, by mesh asset UID
};

// A JPEG file can say in its comments that it is more than a picture, and the client acts on it
// when it decodes one (read from its code, see "Environment maps as the client reads them" in
// lens-engine.md):
// - "mipmaps: true": the picture is the top two thirds; the strip below holds its smaller copies,
//   already blurred, each half the size of the last, side by side from the left.
// - "hdr: true": each 8-bit value stands for a radiance from a fixed table (up to 49), kept as
//   colour over a divisor with the divisor's inverse in alpha, which the Lens's shader undoes.
void applyJpegTags(const QByteArray &data, GpuTexture &texture)
{
    static const float radiance[256] = {
#include "hdrtable.inc"
    };
    bool hdr = false, levels = false;
    for (qsizetype at = 2; at + 4 <= data.size() && quint8(data[at]) == 0xff;) {
        const int marker = quint8(data[at + 1]);
        const qsizetype length = (quint8(data[at + 2]) << 8) | quint8(data[at + 3]);
        if (marker == 0xda || length < 2 || at + 2 + length > data.size())
            break;
        if (marker == 0xfe) {
            const QByteArray comment = data.mid(at + 4, length - 2).trimmed();
            hdr = hdr || comment == "hdr: true";
            levels = levels || comment == "mipmaps: true";
        }
        at += 2 + length;
    }
    if (texture.image.isNull() || (!hdr && !levels))
        return;
    QList<QImage> pictures{texture.image.convertToFormat(QImage::Format_RGBA8888)};
    if (levels) {
        const QImage whole = pictures.takeFirst();
        const int width = whole.width(), height = whole.height() * 2 / 3;
        pictures.append(whole.copy(0, 0, width, height));
        int count = 0;
        while ((std::max(width, height) >> (count + 1)) > 0)
            ++count;
        for (int level = 1; level <= count; ++level) {
            const QRect part(width - (width >> (level - 1)), height, std::max(1, width >> level), std::max(1, height >> level));
            if (!whole.rect().contains(part))
                break;
            pictures.append(whole.copy(part));
        }
    }
    if (hdr)
        for (QImage &picture : pictures)
            for (int y = 0; y < picture.height(); ++y) {
                uchar *row = picture.scanLine(y);
                for (int x = 0; x < picture.width(); ++x, row += 4) {
                    const float r = radiance[row[0]], g = radiance[row[1]], b = radiance[row[2]];
                    const float most = std::max({r, g, b, 1.0f});
                    row[0] = uchar(std::min(255.0f, 255 * r / most + 0.5f));
                    row[1] = uchar(std::min(255.0f, 255 * g / most + 0.5f));
                    row[2] = uchar(std::min(255.0f, 255 * b / most + 0.5f));
                    row[3] = uchar(std::min(255.0f, 255 / most + 0.5f));
                }
            }
    texture.image = pictures.takeFirst();
    texture.levels = pictures;
}

bool loadTextureFile(const QByteArray &zip, const QJsonArray &provider, GpuTexture &texture, QString &error,
                     LensResolveCache *cache)
{
    const auto name = memberName(filePath(provider));
    if (cache && cache->textures.contains(name)) {
        // Only the pixel data comes from the file; the rest of `texture` is the caller's.
        const GpuTexture &stored = cache->textures[name];
        texture.image = stored.image;
        texture.levels = stored.levels;
        texture.compressedLevels = stored.compressedLevels;
        texture.compressedSize = stored.compressedSize;
        texture.compressedAlpha = stored.compressedAlpha;
        return true;
    }
    const auto data = archiveMember(zip, name, 16 * 1024 * 1024);
    if (!(name.endsWith(".pvr") && readPvr(data, texture)) && (data.isEmpty() || !texture.image.loadFromData(data))) {
        error = QStringLiteral("Could not decode texture %1 (%2).").arg(texture.name, QString::fromUtf8(name));
        return false;
    }
    if (name.endsWith(".jpeg") || name.endsWith(".jpg"))
        applyJpegTags(data, texture);
    if (cache)
        cache->textures.insert(name, texture);
    return true;
}

// Which of its frames an animated texture shows at `time`.
int animatedFrame(const QJsonArray &provider, double time)
{
    const auto frames = group(provider, "frames");
    std::vector<StepKey> keys;
    const auto track = group(provider, "track");
    if (value(track, "type").startsWith("Asset.IntStepAnimationTrack"))
        for (const auto &key : field(track, "keys").value("stepKeys").toArray()) {
            // A key value of -1 stands for the end of the sequence (older scenes write
            // "0 at 0 s, -1 at 0.6 s" for "all the frames in 0.6 s"; Lens 29686887229).
            const int value = key.toArray().at(1).toInt();
            keys.push_back({key.toArray().at(0).toDouble(), value < 0 ? int(frames.size()) : value});
        }
    // A texture that does not play by itself is started by a script, so it stays on its first frame.
    const bool autoplay = field(provider, "isAutoplay").value("value").toBool(true);
    int index = animatedSequenceIndex(keys, frames.size(), autoplay ? time : 0,
                                      field(provider, "isReversed").value("value").toBool(false),
                                      field(provider, "isPingPong").value("value").toBool(false));
    const auto animations = group(provider, "animations");
    if (frames.isEmpty() && field(provider, "isWebp").value("value").toBool(false)) {
        // One animated WebP file instead of an atlas. The client (read from its code, see
        // "Animated WebP textures" in lens-engine.md) plays the file's own frame times
        // stretched over the track's length; the keys' values are not used when there are two
        // or fewer. So what is returned here is the place in the track, in thousandths.
        const double length = keys.empty() ? 0 : keys.back().time;
        if (length <= 0 || !autoplay)
            return 0;
        double place = std::fmod(time, length) / length;
        if (field(provider, "isPingPong").value("value").toBool(false) && (int(time / length) & 1))
            place = 1 - place;
        if (field(provider, "isReversed").value("value").toBool(false))
            place = 1 - place;
        return int(std::clamp(place, 0.0, 1.0) * 1000);
    }
    if (!animations.isEmpty()) {
        const auto sequence = group(animations.at(0).toObject().value("children").toArray(), "frames");
        if (index < sequence.size())
            index = field(sequence.at(index).toObject().value("children").toArray(), "val").value("value").toInt(index);
    }
    return index;
}

// The pictures an animated WebP file gives a material, as the client makes them (read from its
// code): each frame laid over the ones before, the whole canvas; red and blue exchanged (the
// decoder is asked for blue first and the bytes go to a red-first texture as they are); and
// alpha below half cut to nothing, the rest spread over the full range. `ends` gets the time
// each frame ends at, in milliseconds from the start (33 each when the file gives none).
QList<QImage> webpCanvases(QByteArray data, QList<int> &ends)
{
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "webp");
    QList<QImage> decoded;
    QList<int> delays;
    for (QImage image = reader.read(); !image.isNull() && decoded.size() < 512; image = reader.read()) {
        image = image.convertToFormat(QImage::Format_RGBA8888).rgbSwapped();
        for (int y = 0; y < image.height(); ++y) {
            uchar *row = image.scanLine(y);
            for (int x = 0; x < image.width(); ++x) {
                uchar &alpha = row[4 * x + 3];
                alpha = alpha < 128 ? 0 : uchar(2 * alpha - 255);
            }
        }
        decoded.append(image);
        delays.append(reader.nextImageDelay());
    }
    const bool timed = std::any_of(delays.begin(), delays.end(), [](int delay) { return delay > 0; });
    int total = 0;
    for (int delay : std::as_const(delays))
        ends.append(total += timed ? std::max(0, delay) : 33);
    return decoded;
}

// Picks the frame an animated texture shows at `time` and loads the atlas
// that holds it. `texture.region` is set to the frame's part of the atlas.
bool resolveAnimatedTexture(const QByteArray &zip, const QJsonArray &provider, double time, GpuTexture &texture,
                            QString &error, LensResolveCache *cache)
{
    const auto frames = group(provider, "frames");
    const auto fail = [&](const QString &reason) {
        error = QStringLiteral("Animated texture %1 %2.").arg(texture.name, reason);
        return false;
    };
    if (frames.isEmpty() && field(provider, "isWebp").value("value").toBool(false)) {
        // An animated WebP file: every frame is decoded once and kept, since a frame can only be
        // reached through the ones before it.
        const QByteArray name = memberName(filePath(provider));
        const auto key = [&](int frame) { return name + '#' + QByteArray::number(frame); };
        LensResolveCache local;
        LensResolveCache &kept = cache ? *cache : local;
        if (!kept.textures.contains(key(0))) {
            QList<int> ends;
            const QList<QImage> decoded = webpCanvases(archiveMember(zip, name, 64 * 1024 * 1024), ends);
            if (decoded.isEmpty())
                return fail("could not be decoded");
            for (int frame = 0; frame < decoded.size(); ++frame) {
                GpuTexture stored;
                stored.image = decoded[frame];
                kept.textures.insert(key(frame), stored);
            }
            QByteArray times;
            for (int end : ends)
                times += QByteArray::number(end) + ' ';
            kept.members.insert(name + "#ends", times);
        }
        // The frame whose time in the file holds the place in the track.
        const QList<QByteArray> ends = kept.members.value(name + "#ends").split(' ');
        const int count = int(ends.size()) - 1;
        const double at = animatedFrame(provider, time) / 1000.0 * (count > 0 ? ends[count - 1].toInt() : 0);
        int index = 0;
        while (index < count - 1 && at >= ends[index].toInt())
            ++index;
        texture.image = kept.textures[key(index)].image;
        return true;
    }
    if (frames.isEmpty())
        return fail("has no frames");
    const int index = animatedFrame(provider, time);
    if (index < 0 || index >= frames.size())
        return fail("names a frame it does not have");
    const auto frame = frames.at(index).toObject().value("children").toArray();
    const auto sampling = field(frame, "samplingRect").value("value").toArray();
    const auto clipping = field(frame, "clippingRect").value("value").toArray();
    const auto untrimmed = field(frame, "untrimmedSize").value("value").toArray();
    if (sampling.size() != 4 || clipping.size() != 4 || untrimmed.size() != 2 ||
        field(frame, "rotated").value("value").toBool(false) || clipping.at(0).toDouble() != 0 ||
        clipping.at(1).toDouble() != 0 || sampling.at(2) != untrimmed.at(0) || sampling.at(3) != untrimmed.at(1))
        return fail("uses trimmed or rotated frames, which are not supported");
    const auto units = group(provider, "textureUnits");
    const int unit = field(frame, "textureId").value("value").toInt(0);
    if (unit < 0 || unit >= units.size())
        return fail("has no image for its frame");
    if (!loadTextureFile(zip, units.at(unit).toObject().value("children").toArray(), texture, error, cache))
        return false;
    const QSizeF size = texture.compressedLevels.isEmpty() ? QSizeF(texture.image.size()) : QSizeF(texture.compressedSize);
    const QRectF pixels(sampling.at(0).toDouble(), sampling.at(1).toDouble(), sampling.at(2).toDouble(),
                        sampling.at(3).toDouble());
    if (size.isEmpty() || pixels.isEmpty() || pixels.left() < 0 || pixels.top() < 0 || pixels.right() > size.width() ||
        pixels.bottom() > size.height())
        return fail("has a frame outside its image");
    // Frame rectangles count rows from the top; texture coordinates start at the bottom row.
    texture.region = QRectF(pixels.left() / size.width(), 1 - pixels.bottom() / size.height(),
                            pixels.width() / size.width(), pixels.height() / size.height());
    return true;
}

// A video texture: the frame the client would show at `time`, decoded with ffmpeg (the
// same decoder the system has; Qt's is not usable without an event loop here). The video
// is 30 frames a second in every captured Lens; looping is the file's automatic play.
bool resolveVideoTexture(const QByteArray &zip, const QJsonArray &provider, const QString &uid, double time,
                         GpuTexture &texture, QString &error, LensResolveCache *cache)
{
    const QByteArray name = memberName(filePath(provider));
    const int frame = int(std::floor(std::max(0.0, time) * 30.0));
    if (cache) {
        cache->videoFrameByUid.insert(uid, frame);
        const QString key = QString::fromUtf8(name) + ':' + QString::number(frame);
        if (cache->videoFrames.contains(key)) {
            texture.image = cache->videoFrames.value(key);
            return true;
        }
    }
    const QByteArray data = archiveMember(zip, name, 64 * 1024 * 1024);
    if (data.isEmpty()) {
        error = QStringLiteral("Could not read the video %1.").arg(QString::fromUtf8(name));
        return false;
    }
    QTemporaryFile file;
    if (!file.open() || file.write(data) != data.size()) {
        error = QStringLiteral("Could not write the video %1 to decode it.").arg(QString::fromUtf8(name));
        return false;
    }
    file.flush();
    QProcess ffmpeg;
    ffmpeg.start(QStringLiteral("ffmpeg"),
                 {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-ss"),
                  QString::number(double(frame) / 30.0, 'f', 3), QStringLiteral("-i"), file.fileName(),
                  QStringLiteral("-frames:v"), QStringLiteral("1"), QStringLiteral("-f"), QStringLiteral("image2pipe"),
                  QStringLiteral("-vcodec"), QStringLiteral("png"), QStringLiteral("-")});
    if (!ffmpeg.waitForFinished(20000)) {
        error = QStringLiteral("Decoding the video %1 timed out.").arg(QString::fromUtf8(name));
        return false;
    }
    QImage image;
    if (!image.loadFromData(ffmpeg.readAllStandardOutput()) || image.isNull()) {
        error = QStringLiteral("Could not decode a frame of the video %1.").arg(QString::fromUtf8(name));
        return false;
    }
    texture.image = image.convertToFormat(QImage::Format_RGBA8888);
    if (cache)
        cache->videoFrames.insert(QString::fromUtf8(name) + ':' + QString::number(frame), texture.image);
    return true;
}

// `uid` names the texture asset; the property supplies the sampler settings.
bool resolveTexture(const QByteArray &zip, const Assets &assets, const QJsonArray &property, const QString &uid,
                    GpuTexture &texture, QString &error)
{
    const auto asset = assets.byUid.value(uid);
    const auto provider = group(asset, "provider");
    const QString type = value(provider, "type");
    texture.filter = field(property, "filteringmode").value("value").toInt(1);
    texture.wrapU = field(property, "wrapmodeU").value("value").toInt(0);
    texture.wrapV = field(property, "wrapmodeV").value("value").toInt(0);
    texture.mipmaps = field(property, "mipmaps").value("value").toBool(false);
    if (type == "Provider.CameraTextureProvider") {
        texture.source = GpuTexture::Source::Camera;
        return true;
    }
    if (type == "Provider.ScreenTextureProvider") {
        texture.source = GpuTexture::Source::Screen;
        return true;
    }
    // The runner reads the frame so far when this names the target being drawn.
    if (type == "Provider.RenderTargetProvider") {
        texture.source = GpuTexture::Source::Target;
        texture.target = uid;
        return true;
    }
    // A mask made from the camera frame (the background, the body, a garment): the renderer supplies it.
    if (type == "Provider.SegmentationTextureProvider") {
        texture.segmentation = value(provider, "selectedMask");
        if (field(provider, "featheringEnabled").value("value").toBool(false))
            texture.segmentationFeather = float(field(provider, "featherSharpness").value("value").toDouble(0.5));
        return true;
    }
    // What a model a script built gives as a picture: supplied by the renderer under this name
    // (see LensDrawList::models).
    if (type == "Provider.ModelOutputTextureProvider") {
        texture.segmentation = QStringLiteral("supplied:model %1 %2").arg(value(provider, "component"), value(provider, "output"));
        return true;
    }
    // The camera picture cut to a face: the renderer supplies it too, under a name of its own
    // (see LensDrawList::faceTextures).
    if (type == "Provider.FaceTextureProvider") {
        texture.segmentation = QStringLiteral("face texture ") + uid;
        return true;
    }
    if (type == "Provider.ImagePickerTextureProvider") {
        const QImage picked = imagePickerImage(uid);
        if (qEnvironmentVariableIsSet("SNAPCAM_DEBUG_IMAGE_PICKER"))
            fprintf(stderr, "image picker %s: %s\n", qPrintable(texture.name), picked.isNull() ? "none chosen" : "using the chosen picture");
        if (picked.isNull()) {
            error = QStringLiteral("Texture %1 uses the image picker; no picture is chosen.").arg(texture.name);
            return false;
        }
        texture.source = GpuTexture::Source::Image;
        texture.image = picked.convertToFormat(QImage::Format_RGBA8888);
        return true;
    }
    if (type == "Provider.VideoTextureProvider") {
        assets.animated = true; // the frame depends on time, so the draw list does too
        return resolveVideoTexture(zip, provider, uid, assets.time, texture, error, assets.cache);
    }
    if (type == "Provider.AnimatedTextureFileProvider") {
        assets.animated = true;
        if (assets.cache && !assets.cache->animatedProviders.contains(uid))
            assets.cache->animatedProviders.insert(uid, provider);
    }
    if (type == "Provider.AnimatedTextureFileProvider")
        return resolveAnimatedTexture(zip, provider, assets.time, texture, error, assets.cache);
    if (type != "Provider.FileTextureProvider") {
        error = QStringLiteral("Texture %1 uses unsupported provider %2.").arg(texture.name, type.isEmpty() ? "none" : type);
        return false;
    }
    return loadTextureFile(zip, provider, texture, error, assets.cache);
}

// What a visual component sets on its material: texture assets by property
// name and float values by property name. Both replace the material's own.
struct Overrides {
    QHash<QString, QString> textures;
    QHash<QString, float> floats;
};

// `emptySlots` lets a texture property without an asset pass (3D materials
// list every slot their shader could use); otherwise it fails the pass, as an
// effect that names a texture it does not have is not drawn.
// `blankForMissing` gives a post effect's empty sampler a plain white picture
// instead of failing the pass: a post-effect graph often lists a slot its
// author left unassigned (Lens 53298900875's Analog TV "ScanlinesTexture" and
// "distortionTexture" are both empty), and the original client still draws it.
bool resolvePass(const QByteArray &zip, const Assets &assets, const QJsonArray &pass, GpuPass &out, QString &error,
                 const Overrides &overrides = {}, bool emptySlots = false, bool blankForMissing = false)
{
    const auto provider = group(pass, "provider");
    const auto name = memberName(filePath(provider));
    if (value(provider, "type") != "Provider.FileShaderProvider" || name.isEmpty()) {
        error = QStringLiteral("Pass has no file shader.");
        return false;
    }
    out.label = QString::fromUtf8(name);
    if (assets.cache && assets.cache->members.contains(name)) {
        out.shader = assets.cache->members.value(name);
    } else {
        out.shader = archiveMember(zip, name, 1024 * 1024);
        if (assets.cache && !out.shader.isEmpty())
            assets.cache->members.insert(name, out.shader);
    }
    if (out.shader.isEmpty()) {
        error = QStringLiteral("Missing shader %1.").arg(out.label);
        return false;
    }
    for (const auto &define : field(pass, "defines").value("value").toArray())
        out.defines.push_back(parsePassDefine(define.toString().toStdString()));
    out.blendMode = field(pass, "blendmode").value("value").toInt(6);
    out.depthTest = field(pass, "depthtest").value("value").toBool(false);
    out.depthWrite = field(pass, "depthwrite").value("value").toBool(false);
    out.twoSided = field(pass, "twosided").value("value").toBool(false);
    out.depthFunc = field(pass, "depthfunc").value("value").toInt(3);
    out.cullMode = field(pass, "cullmode").value("value").toInt(1);
    const auto mask = QByteArray::fromHex(field(pass, "colormask").value("hex").toString().toLatin1());
    if (mask.size() == 4)
        for (int i = 0; i < 4; ++i)
            out.colorMask[i] = mask[i] != 0;

    for (const auto &entry : group(pass, "properties")) {
        const auto property = entry.toObject().value("children").toArray();
        const QString propertyName = value(property, "name");
        const QString type = value(property, "type");
        if (type == "texture") {
            GpuTexture texture;
            texture.name = propertyName;
            const QString uid = overrides.textures.value(propertyName, value(group(property, "value"), "uid"));
            // A slot the material lists but leaves empty: nothing to bind. The
            // shader does not sample it unless a define says so, and if it does
            // the sampler shows up among the unset uniforms.
            if (emptySlots && !assets.byUid.contains(uid)) {
                // A slot the material lists but leaves empty. A shader that samples it
                // sees the client's default white texture; one that does not gets
                // nothing, as before.
                if (out.shader.contains("sampler2D " + propertyName.toUtf8())) {
                    texture.image = QImage(1, 1, QImage::Format_RGBA8888);
                    texture.image.fill(Qt::white);
                    out.textures.append(texture);
                }
                continue;
            }
            // A post effect's unassigned slot samples as a plain white picture,
            // which is what the desktop client shows for one (nothing to distort,
            // no scanlines in the overlay). Before, the whole effect was skipped.
            if (blankForMissing && (uid.isEmpty() || uid == "-1:-1" || !assets.byUid.contains(uid))) {
                texture.image = QImage(1, 1, QImage::Format_RGBA8888);
                texture.image.fill(Qt::white);
                out.textures.append(texture);
                continue;
            }
            if (!resolveTexture(zip, assets, property, uid, texture, error))
                return false;
            // An animated texture is a sheet with one frame named. The pass gets
            // either the frame's UV transform, or, for a shader that computes its
            // own coordinates, a picture of that frame alone.
            if (!texture.region.isEmpty()) {
                const std::string id = propertyName.toStdString();
                // Shaders name the hook themselves, or get it from the engine's
                // DECLARE_TEXTURE macro (std_texture.glsl), which uber.glsl uses.
                const bool takesTransform = out.shader.contains(QByteArray("SC_USE_UV_TRANSFORM_") + propertyName.toUtf8()) ||
                                            out.shader.contains(QByteArray("DECLARE_TEXTURE(") + propertyName.toUtf8() + ")");
                if (!takesTransform && texture.compressedLevels.isEmpty()) {
                    // A shader that computes its own coordinates (a colour lookup
                    // table, Lens 48827730875) cannot be given a UV transform. It
                    // gets the one frame as a picture of its own instead, which is
                    // what the original client's animated texture is to it.
                    const QImage &sheet = texture.image;
                    const QRectF r = texture.region;
                    const QRect crop(qRound(r.x() * sheet.width()), qRound((1 - r.y() - r.height()) * sheet.height()),
                                     qRound(r.width() * sheet.width()), qRound(r.height() * sheet.height()));
                    if (!crop.isEmpty()) {
                        texture.image = sheet.copy(crop.intersected(sheet.rect()));
                        texture.region = {};
                        if (const QString folder = qEnvironmentVariable("SNAPCAM_DUMP_TEXTURES"); !folder.isEmpty()) {
                            static int dumped = 0;
                            texture.image.save(QDir(folder).filePath(QString("%1-%2.png").arg(++dumped).arg(texture.name)));
                        }
                    }
                }
                if (!texture.region.isEmpty() && !takesTransform) {
                    error = QStringLiteral("Shader %1 has no UV transform for animated texture %2.").arg(out.label, propertyName);
                    return false;
                }
                if (!texture.region.isEmpty()) {
                    const auto define = [&](const std::string &name, const std::string &value) {
                        if (std::none_of(out.defines.cbegin(), out.defines.cend(),
                                         [&](const auto &entry) { return entry.first == name; }))
                            out.defines.push_back({name, value});
                    };
                    // Software wrap keeps coordinates inside the frame before the transform.
                    define("SC_USE_UV_TRANSFORM_" + id, "true");
                    define("SC_SOFTWARE_WRAP_MODE_U_" + id, std::to_string(std::clamp(texture.wrapU, 0, 2)));
                    define("SC_SOFTWARE_WRAP_MODE_V_" + id, std::to_string(std::clamp(texture.wrapV, 0, 2)));
                    define("SC_USE_UV_MIN_MAX_" + id, "false");
                    const QRectF r = texture.region;
                    out.uniforms.append({propertyName + "Transform",
                                         {float(r.width()), 0, 0, 0, float(r.height()), 0, float(r.x()), float(r.y()), 1}});
                }
            }
            out.textures.append(texture);
            continue;
        }
        GpuUniform uniform;
        uniform.name = propertyName;
        const auto stored = field(property, "value").value("value");
        if (overrides.floats.contains(propertyName)) {
            uniform.values.append(overrides.floats.value(propertyName));
        } else if (stored.isArray()) {
            for (const auto &component : stored.toArray())
                uniform.values.append(float(component.toDouble()));
        } else if (stored.isBool()) {
            uniform.values.append(stored.toBool() ? 1.0f : 0.0f);
        } else if (stored.isDouble()) {
            uniform.values.append(float(stored.toDouble()));
        } else {
            error = QStringLiteral("Property %1 of type %2 has no readable value.").arg(propertyName, type);
            return false;
        }
        out.uniforms.append(uniform);
    }
    // Component values the material does not list as properties (softSkinRadius in some retouch shaders).
    for (auto it = overrides.floats.cbegin(); it != overrides.floats.cend(); ++it) {
        if (std::none_of(out.uniforms.cbegin(), out.uniforms.cend(),
                         [&](const GpuUniform &uniform) { return uniform.name == it.key(); }))
            out.uniforms.append({it.key(), {it.value()}});
    }
    return true;
}

void collect(const QByteArray &zip, const Assets &assets, const QJsonArray &objects, QList<LensPostEffect> &effects)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") != "Component.PostEffectVisual" ||
                !field(component, "isenabled").value("value").toBool(true))
                continue;
            for (const auto &slotEntry : group(component, "materials")) {
                const auto slot = slotEntry.toObject().value("children").toArray();
                const QString uid = value(group(slot, "material"), "uid");
                const auto material = assets.byUid.value(uid);
                if (value(material, "type") != "Asset.Material")
                    continue;
                LensPostEffect effect;
                effect.component = value(component, "uid");
                effect.object = value(object, "name");
                effect.material = value(material, "name");
                effect.materialUid = value(material, "uid");
                effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
                for (const auto &passEntry : group(material, "passes")) {
                    GpuPass pass;
                    if (!resolvePass(zip, assets, passEntry.toObject().value("children").toArray(), pass,
                                     effect.problem, {}, false, true)) {
                        effect.passes.clear();
                        break;
                    }
                    pass.label = effect.material + " (" + pass.label + ")";
                    effect.passes.append(pass);
                }
                effects.append(effect);
            }
        }
        collect(zip, assets, group(object, "children"), effects);
    }
}

QMatrix4x4 localTransform(const QJsonArray &object)
{
    const auto numbers = [&](const char *name, int count, float fill) {
        const QJsonArray array = field(object, name).value("value").toArray();
        QList<float> out;
        for (int i = 0; i < count; ++i)
            out.append(float(array.at(i).toDouble(i == 3 ? 1 : fill)));
        return out;
    };
    const auto p = numbers("position", 3, 0), r = numbers("rotation", 4, 0), s = numbers("scale", 3, 1);
    QMatrix4x4 matrix;
    matrix.translate(p[0], p[1], p[2]);
    matrix.rotate(QQuaternion(r[3], r[0], r[1], r[2]));
    matrix.scale(s[0], s[1], s[2]);
    return matrix;
}

// Where an object is while the scene is walked.
struct Placement3D {
    QMatrix4x4 world;       // the object in the world
    QMatrix4x4 cameraWorld; // the nearest camera above it
    int headFace = -1;      // 0 or more below a Head
    QMatrix4x4 toHead;      // the object in that head's space
    QString headProblem;
    int attachment = 0;
    std::array<int, 3> attachVertex{0, 0, 0};
    std::array<float, 3> attachWeight{0, 0, 0};
    QString mover;          // a component above that moves objects in a way this does not follow
    LensLookAt look;        // a LookAt on this object or above it
    bool underCamera = false;
};

// SNAPCAM_SPRITE_SIDE overrides the side, for measuring it against the original.
float spriteQuadSide()
{
    static const float side = qEnvironmentVariableIsSet("SNAPCAM_SPRITE_SIDE") ? qEnvironmentVariable("SNAPCAM_SPRITE_SIDE").toFloat() : 1.0f;
    return side;
}

// A SpriteVisual placed in 3D: a flat rectangle in its object's x-y plane,
// facing +z and centered on the object, `side` wide and `height` times that high.
// `width` scales the width the same way. `pivot` is the point of the rectangle
// that sits on the object, from (-1, -1), its lower left corner, to (1, 1).
std::shared_ptr<GpuMesh3D> spriteQuad(bool flipX, bool flipY, float height, float width = 1, QPointF pivot = {})
{
    const float side = spriteQuadSide();
    auto mesh = std::make_shared<GpuMesh3D>();
    for (int i = 0; i < 4; ++i) {
        const float x = i % 2, y = i / 2;
        const float u = flipX ? 1 - x : x, v = flipY ? 1 - y : y;
        mesh->vertices << (x - 0.5f - float(pivot.x()) / 2) * side * width << (y - 0.5f - float(pivot.y()) / 2) * side * height << 0 << 1
                       << 0 << 0 << 1 << 1 << 0 << 0 << 1 << u << v << u << v;
    }
    mesh->indices << 0 << 1 << 2 << 2 << 1 << 3;
    return mesh;
}

// A mesh a script built with MeshBuilder, in the layout stored meshes are drawn from. The
// script names its attributes: position (3), normal (3), tangent (3 or 4), texture0 and
// texture1 (2 each), color (4); others are passed over. Triangles and triangle strips only,
// and no more vertices than 16-bit indices reach. Null when the data does not make a mesh.
std::shared_ptr<GpuMesh3D> scriptMesh(const QJsonObject &built)
{
    struct Part {
        QString name;
        int at, size;
    };
    QList<Part> parts;
    int stride = 0;
    for (const auto &entry : built.value("attributes").toArray()) {
        const int size = entry.toObject().value("components").toInt(0);
        if (size <= 0 || size > 16)
            return nullptr;
        parts.append({entry.toObject().value("name").toString(), stride, size});
        stride += size;
    }
    const QJsonArray values = built.value("vertices").toArray(), stored = built.value("indices").toArray();
    const int topology = built.value("topology").toInt(0);
    const qsizetype count = stride > 0 ? values.size() / stride : 0;
    if (count < 3 || count > 65535 || topology > 1)
        return nullptr;
    const auto part = [&](const char *name) -> const Part * {
        for (const Part &candidate : parts)
            if (candidate.name == QLatin1String(name))
                return &candidate;
        return nullptr;
    };
    const Part *position = part("position"), *normal = part("normal"), *tangent = part("tangent"), *uv0 = part("texture0"),
               *uv1 = part("texture1"), *color = part("color");
    if (!position || position->size < 2)
        return nullptr;
    auto mesh = std::make_shared<GpuMesh3D>();
    for (qsizetype v = 0; v < count; ++v) {
        const auto at = [&](const Part *from, int i, float fallback) {
            return from && i < from->size ? float(values.at(v * stride + from->at + i).toDouble(fallback)) : fallback;
        };
        mesh->vertices << at(position, 0, 0) << at(position, 1, 0) << at(position, 2, 0) << 1
                       << at(normal, 0, 0) << at(normal, 1, 0) << at(normal, 2, 1)
                       << at(tangent, 0, 1) << at(tangent, 1, 0) << at(tangent, 2, 0) << at(tangent, 3, 1)
                       << at(uv0, 0, 0) << at(uv0, 1, 0) << at(uv1 ? uv1 : uv0, 0, 0) << at(uv1 ? uv1 : uv0, 1, 0);
        if (color)
            mesh->colors << at(color, 0, 1) << at(color, 1, 1) << at(color, 2, 1) << at(color, 3, 1);
    }
    QList<quint16> indices;
    for (const auto &entry : stored) {
        const int index = entry.toInt(-1);
        if (index < 0 || index >= count)
            return nullptr;
        indices.append(quint16(index));
    }
    if (topology == 1) { // a strip: each further index makes a triangle with the two before it
        for (qsizetype i = 2; i < indices.size(); ++i) {
            if (i % 2 == 0)
                mesh->indices << indices[i - 2] << indices[i - 1] << indices[i];
            else
                mesh->indices << indices[i - 1] << indices[i - 2] << indices[i];
        }
    } else {
        indices.resize(indices.size() - indices.size() % 3);
        mesh->indices = indices;
    }
    return mesh->indices.isEmpty() ? nullptr : mesh;
}

// SNAPCAM_HAIR_PLACE=old puts wigs by the earlier, fitted rule, for comparing.
bool oldHairPlace()
{
    static const bool old = qEnvironmentVariable("SNAPCAM_HAIR_PLACE") == "old";
    return old;
}

// Fills `guides` (see Assets::hairGuides) and returns the curves on or below `objects`. A curve's points are placed by
// the objects above its own object, not by that object: see "Where a wig sits" in lens-engine.md.
// Components that place their object, and everything below it, at run time.
// (A LookAt does too, and is followed when what it looks at stands still: see collectMeshes.)
const QStringList &movers()
{
    static const QStringList all{"Component.ObjectTracking3D", "Component.ObjectTracking", "Component.LookAtComponent",
                                 "Component.PinToMeshComponent", "Component.Physics.BodyComponent", "Component.DeviceTracking",
                                 "Component.WorldTracking", "Component.MarkerTrackingComponent"};
    return all;
}

QList<QList<QVector3D>> collectSplines(const QJsonArray &objects, const QByteArray &tail, const QMatrix4x4 &parent, Assets &assets, bool placed = false)
{
    auto &guides = assets.hairGuides;
    auto &roots = assets.hairGuideRoots;
    QList<QList<QVector3D>> all;
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        const auto p = field(object, "position").value("value").toArray(), r = field(object, "rotation").value("value").toArray(),
                   sc = field(object, "scale").value("value").toArray();
        QMatrix4x4 world = parent;
        world.translate(float(p.at(0).toDouble()), float(p.at(1).toDouble()), float(p.at(2).toDouble()));
        world.rotate(QQuaternion(float(r.at(3).toDouble(1)), float(r.at(0).toDouble()), float(r.at(1).toDouble()), float(r.at(2).toDouble())));
        world.scale(float(sc.at(0).toDouble(1)), float(sc.at(1).toDouble(1)), float(sc.at(2).toDouble(1)));
        assets.restWorlds.insert(value(object, "uid"), world);
        bool placedHere = placed;
        for (const auto &componentEntry : group(object, "components")) {
            const QString type = value(componentEntry.toObject().value("children").toArray(), "type");
            placedHere = placedHere || type == "Component.Head" || movers().contains(type);
        }
        if (placedHere)
            assets.placedObjects.insert(value(object, "uid"));
        QList<QList<QVector3D>> own = collectSplines(group(object, "children"), tail, world, assets, placedHere);
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            // Older scenes have a collider component of the hair's own; newer ones a general one whose shape is the same file.
            if (value(component, "type") == "Component.HairSimulationColliderComponent" || value(component, "type") == "Physics.ColliderComponent")
                assets.componentObjects.insert(value(component, "uid"), value(object, "uid")), assets.hairColliders.insert(value(component, "uid"), component);
            if (value(component, "type") != "Component.SplineComponent")
                continue;
            const QJsonObject points = field(component, "points");
            const qint64 bytes = points.value("count").toInteger(-1), start = points.value("tailOffset").toInteger(-1);
            if (bytes < 24 || bytes % 12 || bytes > 12 * 4096 || start < 0 || start + bytes > tail.size())
                continue;
            QList<QVector3D> curve;
            for (qint64 at = start; at < start + bytes; at += 12)
                curve.append((oldHairPlace() ? world : parent).map(QVector3D(qFromLittleEndian<float>(tail.constData() + at), qFromLittleEndian<float>(tail.constData() + at + 4),
                                                 qFromLittleEndian<float>(tail.constData() + at + 8))));
            own.append(curve);
        }
        if (own.isEmpty())
            continue;
        guides.insert(value(object, "uid"), own);
        roots.insert(value(object, "uid"), world);
        all += own;
    }
    return all;
}

void collectMeshes(const QByteArray &zip, const Assets &assets, const QJsonArray &objects, const Placement3D &parent,
                   QList<LensMeshEffect> &effects, LensLights &lights, QHash<QString, LensCamera3D> &cameras, const LensRig &rig,
                   QList<LensHeadBinding> *heads = nullptr)
{
    // A ManipulateComponent only moves its object when the user drags it, so
    // until then the stored place stands.
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        const QMatrix4x4 local = localTransform(object);
        Placement3D here = parent;
        here.world = parent.world * local;
        if (parent.headFace >= 0)
            here.toHead = parent.toHead * local;
        const auto components = group(object, "components");
        // First, whether anything on this object moves it: a camera and its
        // tracking component sit on the same object, in either order.
        for (const auto &componentEntry : components) {
            const auto component = componentEntry.toObject().value("children").toArray();
            const QString type = value(component, "type");
            if (!field(component, "isenabled").value("value").toBool(true) || !movers().contains(type) || !here.mover.isEmpty())
                continue;
            // A LookAt whose target stands still is followed: the object is turned when it is drawn.
            // One LookAt under another is not.
            const QString target = value(group(component, "target"), "uid");
            if (type == "Component.LookAtComponent" && !here.look.on && assets.restWorlds.contains(target) && !assets.placedObjects.contains(target)) {
                here.look.on = true;
                here.look.aim = field(component, "aimvector").value("value").toInt(6);
                here.look.up = field(component, "worldup").value("value").toInt(2);
                here.look.mode = field(component, "lookAtMode").value("value").toInt(1);
                const auto offset = field(component, "offsetRot").value("value").toArray();
                if (offset.size() == 4)
                    here.look.offset = QQuaternion(float(offset.at(3).toDouble(1)), float(offset.at(0).toDouble()), float(offset.at(1).toDouble()),
                                                   float(offset.at(2).toDouble()));
                here.look.node = rig.byUid.value(value(object, "uid"), -1);
                here.look.stored = parent.headFace >= 0 ? here.toHead : here.world;
                here.look.targetNode = rig.byUid.value(target, -1);
                here.look.target = assets.restWorlds.value(target);
                continue;
            }
            here.mover = type.mid(10);
        }
        for (const auto &componentEntry : components) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (!field(component, "isenabled").value("value").toBool(true))
                continue;
            const QString type = value(component, "type");
            if (type == "Component.Camera") {
                here.cameraWorld = here.world;
                here.underCamera = true;
                LensCamera3D camera;
                camera.world = here.world;
                camera.orthographic = field(component, "cameratype").value("value").toInt(0) == 1;
                camera.fov = float(field(component, "fov").value("value").toDouble(60));
                camera.size = float(field(component, "size").value("value").toDouble(10));
                camera.nearPlane = float(field(component, "near").value("value").toDouble(1));
                camera.farPlane = float(field(component, "far").value("value").toDouble(1000));
                camera.deviceProperty = field(component, "deviceProperty").value("value").toInt(0);
                camera.mover = here.mover;
                cameras.insert(value(component, "uid"), camera);
            } else if (type == "Component.Head") {
                // The Head object's own transform is replaced by the tracked head.
                here.headFace = field(component, "faceIndex").value("value").toInt(0);
                here.toHead = QMatrix4x4();
                // Older scenes store this field twice (with the same value), which
                // field() treats as ambiguous: take the first.
                here.attachment = 0;
                for (const auto &entry : component)
                    if (entry.toObject().value("name") == "attachmentPointType") {
                        here.attachment = entry.toObject().value("value").toInt(0);
                        break;
                    }
                for (int i = 0; i < 3; ++i) {
                    here.attachVertex[i] = field(component, QStringLiteral("attachedBarycentricVertexIndex%1").arg(i)).value("value").toInt(0);
                    here.attachWeight[i] =
                        float(field(component, QStringLiteral("attachedBarycentricVertexWeight%1").arg(i)).value("value").toDouble(0));
                }
                // A Head that hangs under no camera is placed by tracking like any other:
                // the 3D hats and hair of a head binding are drawn (Lens 49171090876's
                // loose head draws its hat, 13.50 to 12.56 against the original). The
                // strict rule that skipped every loose head is kept as a switch for
                // comparing: SNAPCAM_HIDE_LOOSE_HEADS=1.
                static const bool hideLooseHeads = qEnvironmentVariableIntValue("SNAPCAM_HIDE_LOOSE_HEADS");
                here.headProblem = hideLooseHeads && !here.underCamera ? QStringLiteral("Its Head is not under a camera.")
                                   : here.attachment == 0 || here.attachment == 2 || here.attachment == 4 || here.attachment == 5
                                       ? QString()
                                       : QStringLiteral("Head attachment point %1 is not supported.").arg(here.attachment);
                if (heads)
                    heads->append({value(object, "uid"), here.headFace, here.attachment, here.attachVertex, here.attachWeight,
                                   here.underCamera ? here.cameraWorld : QMatrix4x4()});
            } else if (type == "Component.LightSource") {
                const int kind = field(component, "lighttype").value("value").toInt(-1);
                const auto color = field(component, "color").value("value").toArray();
                const float intensity = float(field(component, "intensity").value("value").toDouble(1));
                if (kind == 2) {
                    // A directional light shines along its object's negative z axis. Shaders
                    // take the direction toward the light (the engine's L vector, as they
                    // compute it for point lights), so that is the positive z axis.
                    lights.directional.append({here.world.mapVector(QVector3D(0, 0, 1)).normalized(),
                                               QVector3D(color.at(0).toDouble(1), color.at(1).toDouble(1), color.at(2).toDouble(1)) * intensity});
                } else if (kind == 1) {
                    // A point light shines from its object's place. (Under a tracked head it is taken where the scene stores it.)
                    lights.points.append({here.world.map(QVector3D(0, 0, 0)),
                                          QVector3D(color.at(0).toDouble(1), color.at(1).toDouble(1), color.at(2).toDouble(1)) * intensity});
                } else if ((kind == 4 || kind == 6) && !(field(component, "useEnvmap").value("value").toBool(false) &&
                                                         assets.byUid.contains(value(group(component, "diffuseEnvTexture"), "uid")))) {
                    // An ambient light without an environment map lights every surface alike.
                    if (intensity > 0)
                        lights.ambient.append(QVector3D(color.at(0).toDouble(1), color.at(1).toDouble(1), color.at(2).toDouble(1)) * intensity);
                } else if (kind == 4 || kind == 6) {
                    // Environment maps are sampled trilinear and held at their edges, as the client's one sampler for them has it.
                    const QJsonArray sampler{QJsonObject{{"name", "filteringmode"}, {"value", 2}}, QJsonObject{{"name", "wrapmodeU"}, {"value", 0}},
                                             QJsonObject{{"name", "wrapmodeV"}, {"value", 0}}, QJsonObject{{"name", "mipmaps"}, {"value", true}}};
                    QString problem;
                    GpuTexture diffuse, specular;
                    diffuse.name = "sc_EnvmapDiffuse";
                    specular.name = "sc_EnvmapSpecular";
                    if (resolveTexture(zip, assets, sampler, value(group(component, "diffuseEnvTexture"), "uid"), diffuse, problem) &&
                        resolveTexture(zip, assets, sampler, value(group(component, "specularEnvTexture"), "uid"), specular, problem)) {
                        lights.hasEnvironment = true;
                        lights.envDiffuse = diffuse;
                        lights.envSpecular = specular;
                        lights.envExposure = float(field(component, "envmapExposure").value("value").toDouble(1));
                        lights.envRotation = float(field(component, "envmapRotation").value("value").toDouble(0));
                    }
                }
            }
        }
        bool hasAligner = false, hasScreenTransform = false;
        for (const auto &componentEntry : components) {
            const QString type = value(componentEntry.toObject().value("children").toArray(), "type");
            hasAligner = hasAligner || type == "Component.SpriteAligner";
            hasScreenTransform = hasScreenTransform || type == "Component.ScreenTransform";
        }
        for (const auto &componentEntry : components) {
            const auto component = componentEntry.toObject().value("children").toArray();
            // Older scenes call the same component MeshVisual.
            const QString visualType = value(component, "type");
            // A sprite with a SpriteAligner is placed on the screen (collectImages).
            // An Image without a ScreenTransform is a flat picture in 3D too (hats and
            // eye patches on a head binding).
            const bool flatImage = visualType == "Component.Image" && !hasScreenTransform;
            const bool sprite = (visualType == "Component.SpriteVisual" && !hasAligner) || flatImage;
            // A wig: ribbons grown from guide curves, drawn with the Lens's simpler hair material.
            const bool hair = visualType == "Component.HairVisual";
            if ((visualType != "Component.RenderMeshVisual" && visualType != "Component.MeshVisual" && !sprite && !hair) ||
                !field(component, "isenabled").value("value").toBool(true))
                continue;
            QString meshProblem = here.headFace >= 0 ? here.headProblem
                                  : here.mover.isEmpty() ? QString()
                                                         : QStringLiteral("Placed by %1, which is not supported.").arg(here.mover);
            std::shared_ptr<GpuMesh3D> mesh;
            bool spriteFlipX = false, spriteFlipY = false;
            std::shared_ptr<LensMeshSkin> meshSkin;
            QList<int> boneNodes;
            bool trackedFace = false, faceEyes = false, faceMouth = false, faceSkin = true, faceEyeCorners = false;
            int trackedFaceIndex = 0;
            const QString skinUid = value(group(component, "skin"), "uid");
            // The tracked face is placed by tracking, wherever its object sits in the scene.
            if (value(group(assets.byUid.value(value(group(component, "mesh"), "uid")), "provider"), "type") ==
                "Provider.FaceRenderObjectProvider")
                meshProblem.clear();
            QList<std::shared_ptr<GpuMesh3D>> hairParts;
            if (hair && meshProblem.isEmpty()) {
                LensHairSettings settings;
                const auto number = [&](const char *name, double fallback) { return field(component, name).value("value").toDouble(fallback); };
                settings.controlVertices = int(number("controlVerticesCount", 20));
                settings.instances = int(number("hairstyleInstanceCount", 15));
                settings.noise = float(number("hairstyleNoise", 0.85));
                settings.clumps = int(number("clumpInstanceCount", 3));
                settings.clumpRadius = float(number("clumpRadius", 0.5));
                settings.clumpTipScale = float(number("clumpTipScale", -0.1));
                settings.neighborRadius = float(number("strandNeighborRadius", 4));
                settings.neighborCos = float(number("strandNeighborCosThreshold", 0.44));
                settings.neighborLength = float(number("strandNeighborLengthThreshold", 17.3));
                settings.cut = float(number("strandCut", 1));
                const auto stored = field(component, "gravity").value("value").toArray();
                const QVector3D sceneGravity(float(stored.at(0).toDouble(0)), float(stored.at(1).toDouble(-0.7)), float(stored.at(2).toDouble(0)));
                settings.gravity = assets.hairGravity.value(value(component, "uid"), sceneGravity);
                // Wind is a second steady force on the hair. How the client weighs it against
                // gravity is not known: 0.15 is chosen by eye on Lens 56917640886, whose
                // wind of (1, 100, 9) holds its hair straight up against a gravity of -0.3.
                if (field(component, "windEnabled").value("value").toBool(false)) {
                    const auto wind = field(component, "windForce").value("value").toArray();
                    settings.gravity += QVector3D(float(wind.at(0).toDouble(0)), float(wind.at(1).toDouble(0)), float(wind.at(2).toDouble(0))) * 0.15f;
                }
                settings.bendStiffness = float(number("bendStiffness", 1000));
                settings.stretchStiffness = float(number("stretchStiffness", 0));
                settings.twistStiffness = float(number("twistStiffness", 0));
                settings.collapseStiffness = float(number("collapseStiffness", 0));
                settings.preserveStiffness = float(number("preserveStiffness", 0));
                settings.damping = float(number("damp", 0));
                settings.friction = float(number("friction", 0));
                settings.colliderCollision = field(component, "colliderCollisionEnabled").value("value").toBool(true);
                settings.colliderStiffness = float(number("colliderCollisionStiffness", 0));
                settings.colliderFriction = float(number("colliderCollisionFriction", 0));
                settings.strandCollision = field(component, "strandCollisionEnabled").value("value").toBool(false);
                settings.strandRadius = float(number("strandCollisionRadius", 0));
                settings.strandStiffness = float(number("strandCollisionStiffness", 0));
                settings.strandFriction = float(number("strandCollisionFriction", 0));
                settings.solverFrameRate = int(number("frameRate", 30));
                settings.colliderOffset = float(number("colliderCollisionOffset", 0.8));
                // **Where the wig sits.** A guide curve's points are placed by the objects above the
                // curve's own object (so by where its group stands in the scene, not by the curve
                // object's own turn), and those places are then read as the hair object's own
                // coordinates. That is why a hair object whose curves were drawn lying down is
                // itself turned a quarter (Lens 56917640886), and why the hair objects stand some
                // forty units from the head: the guide groups do too. The strands are grown and
                // bent in the head's space, where gravity and the head's collider are, and then
                // moved back (settings.place). Read from nine Lenses' scenes, not from the client.
                // SNAPCAM_HAIR_X, _Y, _Z move the wig, for comparing; SNAPCAM_HAIR_PLACE=old is the
                // earlier rule (the guides' own coordinates taken as the head's).
                const QString guideUid = value(group(component, "hairstylesGuides"), "uid");
                QList<QList<QVector3D>> curves = assets.hairGuides.value(guideUid);
                QMatrix4x4 toObject = oldHairPlace() ? here.toHead.inverted() * assets.hairGuideRoots.value(guideUid).inverted() : here.toHead;
                // Newer scenes keep the guides in a file of their own: strands of points, in the
                // same record layout as the scene. Their coordinates are taken the same way.
                const auto hairData = assets.byUid.value(value(group(component, "hairDataAsset"), "uid"));
                if (curves.isEmpty() && value(group(hairData, "provider"), "type") == "Provider.HairDataFileProvider") {
                    QString ignored;
                    const QJsonObject tree = decodeSceneRecords(
                        archiveMember(zip, memberName(value(group(group(hairData, "provider"), "fileInfo"), "path")), 16 * 1024 * 1024), ignored);
                    for (const auto &list : group(tree.value("records").toArray(), "strands")) {
                        for (const auto &strandEntry : list.toObject().value("children").toArray()) {
                            QList<QVector3D> curve;
                            for (const auto &pointEntry : strandEntry.toObject().value("children").toArray()) {
                                const auto xyz = field(pointEntry.toObject().value("children").toArray(), "point").value("value").toArray();
                                if (xyz.size() == 3)
                                    curve.append(QVector3D(float(xyz[0].toDouble()), float(xyz[1].toDouble()), float(xyz[2].toDouble())));
                            }
                            if (curve.size() >= 2 && curves.size() < 4096)
                                curves.append(curve);
                        }
                    }
                    toObject = oldHairPlace() ? here.toHead.inverted() : here.toHead;
                }
                if (!oldHairPlace()) {
                    settings.place = here.toHead.inverted();
                    // The head the hair rests on is the Lens's own collider: a file of distances with the box
                    // of its shape at the start, placed by its object and the component's offset and scale.
                    // Only the box is read; the head is taken as the ellipsoid that fills it.
                    for (const auto &entry : group(component, "colliderComponents")) {
                        const QString colliderUid = value(group(entry.toObject().value("children").toArray(), "colliderComponent"), "uid");
                        const QString objectUid = assets.componentObjects.value(colliderUid);
                        if (objectUid.isEmpty() || !assets.restWorlds.contains(value(object, "uid")))
                            continue;
                        const QJsonArray collider = assets.hairColliders.value(colliderUid);
                        const bool general = value(collider, "type") == "Physics.ColliderComponent";
                        const auto asset = assets.byUid.value(value(group(general ? group(collider, "shape") : collider, "asset"), "uid"));
                        const QByteArray file = archiveMember(zip, memberName(value(group(asset, "provider"), "filename")), 4 * 1024 * 1024);
                        if (file.size() < 28)
                            continue;
                        const auto number = [&](int at) { return qFromLittleEndian<float>(file.constData() + 4 + at * 4); };
                        const QVector3D low(number(0), number(1), number(2)), high(number(3), number(4), number(5));
                        const auto triple = [&](const char *name, float fallback) {
                            const auto v = field(collider, name).value("value").toArray();
                            return QVector3D(float(v.at(0).toDouble(fallback)), float(v.at(1).toDouble(fallback)), float(v.at(2).toDouble(fallback)));
                        };
                        const QVector3D offset = triple("offset", 0), scale = triple("scale", 1);
                        // The collider's object in the head's space: both as the scene stores them.
                        const QMatrix4x4 headRest = assets.restWorlds.value(value(object, "uid")) * here.toHead.inverted();
                        const QMatrix4x4 inHead = headRest.inverted() * assets.restWorlds.value(objectUid);
                        const QVector3D size(inHead.column(0).toVector3D().length(), inHead.column(1).toVector3D().length(),
                                             inHead.column(2).toVector3D().length());
                        if (!(high.x() > low.x() && high.y() > low.y() && high.z() > low.z()))
                            continue;
                        settings.headCentre = inHead.map((low + high) / 2 * scale + offset);
                        settings.headRadii = (high - low) / 2 * scale * size;
                        if (qEnvironmentVariableIsSet("SNAPCAM_HAIR_REPORT"))
                            fprintf(stderr, "hair collider %s: centre %.2f %.2f %.2f radii %.2f %.2f %.2f\n", qPrintable(value(object, "name")),
                                    settings.headCentre.x(), settings.headCentre.y(), settings.headCentre.z(), settings.headRadii.x(), settings.headRadii.y(),
                                    settings.headRadii.z());
                        break;
                    }
                }
                // **Fitted, not understood.** With the rule above every wig sits low: its crown is at the
                // hairline where the original's covers the top of the head. Raising all of them by the
                // same two units (in the head's space) brings the fourteen captured hair Lenses nearest
                // their originals (summed scores: none 181.1, one 172.9, two 170.2, three 174.2, four
                // 180.7). Three units fitted best while the head occluder still hid the hair behind its
                // outline (see lensshader.cpp, depth buffer mode). Nothing in the scenes accounts for it.
                // SNAPCAM_HAIR_LIFT sets another height, 0 for the rule alone.
                static const float hairLift = qEnvironmentVariable("SNAPCAM_HAIR_LIFT", "2").toFloat();
                static const QVector3D nudge(qEnvironmentVariable("SNAPCAM_HAIR_X", "0").toFloat(), qEnvironmentVariable("SNAPCAM_HAIR_Y", "0").toFloat(),
                                             qEnvironmentVariable("SNAPCAM_HAIR_Z", "0").toFloat());
                for (auto &curve : curves)
                    for (QVector3D &point : curve)
                        point = toObject.map(point) + (oldHairPlace() ? here.toHead.inverted().mapVector(nudge) : nudge + QVector3D(0, hairLift, 0));
                {
                    // **Fitted, not understood**, like the lift: every wig also leans back a little against
                    // its original, so the hairline sits high on the forehead and the ends hang long. Turned
                    // forward about the head collider's middle by four degrees, the fourteen captured hair
                    // Lenses that draw sum to 349.6 at the captures' timing (none 351.6, eight 350.9, twelve
                    // 356.6). The best angle differs by Lens (from none for 57403400876 to twelve or more
                    // for 56798080880), so something else is behind it: the head's own pitch, or the shape
                    // the client's hair simulation gives. SNAPCAM_HAIR_PITCH sets another angle, in degrees.
                    static const float pitch = qEnvironmentVariable("SNAPCAM_HAIR_PITCH", "4").toFloat();
                    if (pitch != 0 && !oldHairPlace()) {
                        QMatrix4x4 turn;
                        turn.translate(settings.headCentre);
                        turn.rotate(pitch, 1, 0, 0);
                        turn.translate(-settings.headCentre);
                        for (auto &curve : curves)
                            for (QVector3D &point : curve)
                                point = turn.map(point);
                    }
                }
                // Hair whose author leaves the shape to the simulation (no bend stiffness)
                // settles under gravity; the rest keeps the analytic bend, which fits them
                // better than the settle does (judged on the 16 hair Lenses).
                // Hair the author leaves entirely to the simulation (no bend stiffness) is
                // settled under gravity when the pull points mostly down -- that is the free
                // hang the client's simulation reaches (59477390881). A strong sideways or
                // forward pull is wind-like, which a free hang does not model, and those Lenses
                // are left out as before (59919690880: its hair was a sea urchin drawn from the
                // rays). Hair with bend stiffness keeps the analytic bend, which fits it better
                // than the settle (judged on the 16 hair Lenses).
                bool drawn = true;
                if (settings.bendStiffness <= 0) {
                    // The scene's own gravity decides whether this is a free hang; a script
                    // that turns the pull sideways each frame is not drawn (as before).
                    const QVector3D pull = sceneGravity;
                    const bool downwards = std::abs(pull.y()) >= std::abs(pull.x()) && std::abs(pull.y()) >= std::abs(pull.z());
                    if (downwards) {
                        settleGuides(curves, settings);
                        settings.settled = true;
                    } else {
                        drawn = false;
                        meshProblem = QStringLiteral("Its shape comes entirely from the hair simulation, which is not supported.");
                    }
                }
                if (drawn)
                    hairParts = buildHairMeshes(curves, settings);
                if (hairParts.isEmpty() && meshProblem.isEmpty())
                    meshProblem = QStringLiteral("Its guide curves could not be read.");
                else if (!hairParts.isEmpty())
                    mesh = hairParts.first();
            } else if (sprite && meshProblem.isEmpty()) {
                const auto plane = group(component, "proceduralPlane");
                // A sprite keeps these in its plane, an Image on itself.
                spriteFlipX = field(flatImage ? component : plane, "flipX").value("value").toBool(false);
                spriteFlipY = field(flatImage ? component : plane, "flipY").value("value").toBool(false);
            } else if (meshProblem.isEmpty() && assets.scriptMeshes.contains(value(group(component, "mesh"), "uid"))) {
                mesh = assets.scriptMeshes.value(value(group(component, "mesh"), "uid")); // built by a script
            } else if (meshProblem.isEmpty()) {
                const auto meshAsset = assets.byUid.value(value(group(component, "mesh"), "uid"));
                const QString provider = value(group(meshAsset, "provider"), "type");
                const QByteArray name = memberName(filePath(group(meshAsset, "provider")));
                if (provider == "Provider.FaceRenderObjectProvider") {
                    // The tracked face itself as a mesh (TrackingData/Mesh_V2, Mesh_V3), not a
                    // file. The renderer stands in for it with the tracked face points, which
                    // cover the face but not the skull or ears, nor the eyes alone.
                    const auto faceProvider = group(meshAsset, "provider");
                    trackedFace = true;
                    trackedFaceIndex = field(faceProvider, "faceIndex").value("value").toInt(0);
                    faceEyes = field(faceProvider, "enableEye").value("value").toBool(false);
                    faceMouth = field(faceProvider, "enableMouth").value("value").toBool(false);
                    faceSkin = field(faceProvider, "enableFace").value("value").toBool(true);
                    faceEyeCorners = field(faceProvider, "enableEyeCorner").value("value").toBool(faceEyes);
                } else if (provider != "Provider.FileRenderObjectProvider") {
                    meshProblem = QStringLiteral("Its mesh comes from %1, which is not supported.").arg(provider.isEmpty() ? "nothing" : provider);
                } else if (assets.cache && assets.cache->meshes.contains(name)) {
                    mesh = assets.cache->meshes.value(name);
                    meshSkin = assets.cache->skins.value(name);
                } else {
                    auto readSkin = std::make_shared<LensMeshSkin>();
                    mesh = readLensMesh(archiveMember(zip, name, 16 * 1024 * 1024), meshProblem, readSkin.get());
                    if (mesh && !readSkin->bones.isEmpty())
                        meshSkin = readSkin;
                    if (mesh && assets.cache) {
                        assets.cache->meshes.insert(name, mesh);
                        if (meshSkin)
                            assets.cache->skins.insert(name, meshSkin);
                    }
                }
                // A skinned mesh is moved by scene objects, which its Skin component names bone by bone.
                // A visual that names no Skin draws the mesh as it was made, placed by its own object
                // (Lens 58298990883: a dummy's head, taken from a posed figure and put over the face).
                if (mesh && meshSkin && !rig.skins.contains(skinUid))
                    meshSkin.reset();
                if (mesh && meshSkin) {
                    const QHash<QString, int> bones = rig.skins.value(skinUid);
                    // A bone whose object is gone from the scene (an author deletes parts of a figure and
                    // the Skin still lists them) holds its part of the mesh as it was made, under the
                    // visual's own object: -1 here. With no bone left at all there is nothing to pose.
                    if (bones.isEmpty())
                        meshProblem = QStringLiteral("Its skin has no object for any bone.");
                    for (const QString &bone : std::as_const(meshSkin->bones)) {
                        if (!meshProblem.isEmpty())
                            break;
                        boneNodes.append(bones.value(bone, -1));
                    }
                }
                if (!mesh && !trackedFace && !sprite && meshProblem.isEmpty())
                    meshProblem = QStringLiteral("Could not read mesh %1.").arg(QString::fromUtf8(name));
            }
            // A wig has one material: the fallback one, whose shader needs nothing but the ribbons.
            // Newer scenes have no fallback material: their hair shader has the same simple mode
            // built in, behind a switch.
            const bool ownFallback = value(assets.byUid.value(value(group(component, "fallbackHairMaterial"), "uid")), "type") == "Asset.Material";
            const QJsonArray materialSlots = hair ? QJsonArray{QJsonObject{{"children", QJsonArray{QJsonObject{
                                                {"name", "material"}, {"children", group(component, ownFallback ? "fallbackHairMaterial" : "hairMaterial")}}}}}}
                                          : group(component, "materials");
            const qsizetype firstEffect = effects.size();
            for (const auto &slotEntry : materialSlots) {
                const auto slot = slotEntry.toObject().value("children").toArray();
                const auto material = assets.byUid.value(value(group(slot, "material"), "uid"));
                if (value(material, "type") != "Asset.Material")
                    continue;
                LensMeshEffect effect;
                effect.component = value(component, "uid");
                effect.object = value(object, "name");
                effect.material = value(material, "name");
                effect.materialUid = value(material, "uid");
                effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
                effect.space = field(component, "renderSpace").value("value").toInt(1);
                effect.headFace = here.headFace;
                effect.attachment = here.attachment;
                effect.attachVertex = here.attachVertex;
                effect.attachWeight = here.attachWeight;
                effect.toHead = here.toHead;
                effect.cameraWorld = here.cameraWorld;
                effect.world = here.world;
                effect.look = here.look;
                effect.node = rig.byUid.value(value(object, "uid"), -1);
                effect.skin = meshSkin;
                effect.trackedFace = trackedFace;
                effect.trackedFaceIndex = trackedFaceIndex;
                effect.faceEyes = faceEyes;
                effect.faceMouth = faceMouth;
                effect.faceSkin = faceSkin;
                effect.faceEyeCorners = faceEyeCorners;
                effect.boneNodes = boneNodes;
                effect.mesh = mesh;
                effect.problem = meshProblem;
                for (const auto &passEntry : group(material, "passes")) {
                    GpuPass pass;
                    QString passProblem;
                    if (!resolvePass(zip, assets, passEntry.toObject().value("children").toArray(), pass, passProblem, {}, true,
                                     hair)) {
                        if (effect.problem.isEmpty())
                            effect.problem = passProblem;
                        effect.passes.clear();
                        break;
                    }
                    pass.label = effect.material + " (" + pass.label + ")";
                    if (hair) {
                        // Colours and other settings are the main hair material's wherever the two
                        // shaders share a name: authors recolour that one and leave the fallback
                        // material as it came (Lens 56917640886: green hair, a red fallback).
                        if (!ownFallback)
                            pass.defines.push_back({"sc_HairFallbackMode", "1"});
                        const auto mainMaterial = assets.byUid.value(value(group(component, "hairMaterial"), "uid"));
                        for (const auto &mainEntry : ownFallback ? group(mainMaterial, "passes") : QJsonArray()) {
                            GpuPass mainPass;
                            QString ignored;
                            if (!resolvePass(zip, assets, mainEntry.toObject().value("children").toArray(), mainPass, ignored, {}, true))
                                continue;
                            for (GpuUniform &uniform : pass.uniforms)
                                for (const GpuUniform &theirs : std::as_const(mainPass.uniforms))
                                    if (theirs.name == uniform.name && theirs.values.size() == uniform.values.size())
                                        uniform.values = theirs.values;
                            // **An addition to the Lens's own shader.** The wig's smoothing pass blurs along
                            // strand directions that the full hair shader writes to a second output
                            // (`sc_FragData1=vec4(tangent.xy*0.5+0.5,1.0,blurMultiplier)`). The simple shader
                            // drawn here computes the same `tangent` and stops short of writing it, since the
                            // client never smooths in that mode. That one line is given to it, with the full
                            // material's blurMultiplier, so a wig drawn this way is smoothed as the original's is.
                            static const QByteArray written("\tsc_FragData0=result;"), direction("vec2 tangent=hairTextureUV.zw;"),
                                shared("varying vec4 hairTextureUV;");
                            if (pass.shader.count(written) == 1 && pass.shader.contains(direction) && pass.shader.count(shared) == 1 &&
                                !pass.shader.contains("sc_FragData1") && !pass.shader.contains("blurMultiplier")) {
                                for (const GpuUniform &theirs : std::as_const(mainPass.uniforms)) {
                                    if (theirs.name != "blurMultiplier" || theirs.values.size() != 1)
                                        continue;
                                    pass.shader.replace(shared, "uniform float blurMultiplier;\n" + shared);
                                    pass.shader.replace(written, written + "\n#if sc_FragDataCount > 1\n\tsc_FragData1=vec4(tangent.xy*0.5+0.5,1.0,blurMultiplier);\n#endif");
                                    pass.uniforms.append(theirs);
                                    break;
                                }
                            }
                            break;
                        }
                        // The ribbons' width and taper are the component's; the material stores zeros for them.
                        static const float widthScale = qEnvironmentVariable("SNAPCAM_HAIR_WIDTH", "1").toFloat();
                        for (const char *name : {"strandWidth", "strandTaper"}) {
                            float fromComponent = float(field(component, name).value("value").toDouble(name[6] == 'W' ? 0.6 : 1));
                            if (name[6] == 'W')
                                fromComponent *= widthScale;
                            bool found = false;
                            for (GpuUniform &uniform : pass.uniforms)
                                if (uniform.name == name) {
                                    uniform.values = {fromComponent};
                                    found = true;
                                }
                            if (!found)
                                pass.uniforms.append({QString::fromLatin1(name), {fromComponent}});
                        }
                    }
                    effect.passes.append(pass);
                }
                if (sprite && effect.problem.isEmpty()) {
                    // The sprite is as wide as its object's x scale and keeps its
                    // picture's shape: the object's y scale does not stretch it
                    // (seen on Lens 29686887229, scale (5.5, 32, 32), drawn round).
                    double shape = 1;
                    if (!effect.passes.isEmpty() && !effect.passes.first().textures.isEmpty()) {
                        const GpuTexture &picture = effect.passes.first().textures.first();
                        QSizeF size = picture.compressedLevels.isEmpty() ? QSizeF(picture.image.size()) : QSizeF(picture.compressedSize);
                        if (!picture.region.isEmpty())
                            size = QSizeF(size.width() * picture.region.width(), size.height() * picture.region.height());
                        if (!size.isEmpty())
                            shape = size.height() / size.width();
                    }
                    const auto scale = field(object, "scale").value("value").toArray();
                    const double sx = scale.at(0).toDouble(1), sy = scale.at(1).toDouble(1);
                    if (flatImage) {
                        // An Image's rectangle is its object's x and y scale. Stretch mode 2 fills
                        // it; 0 fits the picture inside, keeping its shape; 1 covers it. Seen on
                        // Lenses 33283320876 (a hat, mode 2) and 49171090876 (a hat, mode 0,
                        // drawn wide in a tall rectangle). The pivot is taken within the picture.
                        int stretch = field(component, "stretchMode").value("value").toInt(2);
                        // SNAPCAM_IMAGE_RULE=1 or 2 reads mode 0 as covering or stretching, for comparing with captures.
                        static const int rule = qEnvironmentVariableIntValue("SNAPCAM_IMAGE_RULE");
                        if (stretch == 0 && rule)
                            stretch = rule;
                        float wide = 1, high = 1;
                        if (stretch != 2 && sx != 0 && sy != 0) {
                            const double box = std::abs(sy / sx); // the rectangle's height over its width
                            // Fitting inside: the width limits when the picture is flatter than the rectangle. Covering: the other way.
                            const bool fitWidth = (shape <= box) == (stretch != 1);
                            if (fitWidth)
                                high = float(shape / box);
                            else
                                wide = float(box / shape);
                        }
                        const auto pivot = field(component, "pivot").value("value").toArray();
                        effect.mesh = spriteQuad(spriteFlipX, spriteFlipY, high, wide, QPointF(pivot.at(0).toDouble(0), pivot.at(1).toDouble(0)));
                    } else {
                        // A sprite's pivot is kept in its plane: the point of the rectangle that sits on the object
                        // (Lens 58042880884 hangs a tall picture of a costume from its top edge, pivot (0, 1)).
                        const auto pivot = field(group(component, "proceduralPlane"), "pivot").value("value").toArray();
                        // The rectangle is the object's x and y scale; the picture is fitted inside it, keeping
                        // its shape; the pivot is measured on the rectangle.
                        float wide = 1, high = 1;
                        if (sx != 0 && sy != 0) {
                            const double box = std::abs(sy / sx);
                            if (shape <= box)
                                high = float(shape / box);
                            else
                                wide = float(box / shape);
                        }
                        effect.mesh = spriteQuad(spriteFlipX, spriteFlipY, high, wide,
                                                 QPointF(pivot.at(0).toDouble(0) / wide, pivot.at(1).toDouble(0) / high));
                    }
                }
                effects.append(effect);
            }
            // The rest of a large wig: the same effect over each further part.
            if (effects.size() > firstEffect)
                for (qsizetype part = 1; part < hairParts.size(); ++part) {
                    LensMeshEffect more = effects[firstEffect];
                    more.mesh = hairParts[part];
                    effects.append(more);
                }
        }
        collectMeshes(zip, assets, group(object, "children"), here, effects, lights, cameras, rig, heads);
    }
}

void collectStretches(const QJsonArray &objects, QHash<QString, LensStretchEffect> &effects)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") != "Component.FaceStretchVisual" || !field(component, "isenabled").value("value").toBool(true))
                continue;
            LensStretchEffect effect;
            effect.component = value(component, "uid");
            effect.object = value(object, "name");
            effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
            effect.faceIndex = field(component, "faceIndex").value("value").toInt(0);
            effect.moves = QList<QVector3D>(115);
            effect.control = QList<double>(115);
            for (const auto &item : group(component, "deformationDataBinary")) {
                const auto feature = item.toObject().value("children").toArray();
                const auto points = field(feature, "featurePoints").value("value").toArray();
                const double intensity = field(feature, "featureIntensity").value("value").toDouble(1);
                LensStretchEffect::Feature kept{value(feature, "featureName"), intensity, QList<QVector3D>(effect.moves.size())};
                if (points.size() != effect.moves.size()) {
                    effect.problem = QStringLiteral("A stretch feature has %1 points, not 115.").arg(points.size());
                    break;
                }
                for (int i = 0; i < points.size(); ++i) {
                    const auto values = points[i].toObject().value("values").toArray();
                    if (points[i].toObject().value("index").toInt(-1) != i || values.size() != 4) {
                        effect.problem = QStringLiteral("A stretch feature's points are not in order.");
                        break;
                    }
                    kept.moves[i] = QVector3D(float(values[1].toDouble()), float(values[2].toDouble()), float(values[3].toDouble()));
                    effect.moves[i] += kept.moves[i] * float(intensity);
                    if (values[0].toDouble() > 0)
                        effect.control[i] = values[0].toDouble();
                }
                effect.features.append(kept);
            }
            // Older scenes keep the same as text ("deformationData"): the number of features, then for each
            // its name, its number of points and a line "index flag x y z" for every point. The
            // intensities are in "features", by name.
            if (effect.features.isEmpty() && effect.problem.isEmpty()) {
                QHash<QString, double> intensities;
                for (const auto &item : group(component, "features")) {
                    const auto feature = item.toObject().value("children").toArray();
                    intensities.insert(value(feature, "name"), field(feature, "intensity").value("value").toDouble(1));
                }
                const QStringList lines = value(component, "deformationData").split('\n');
                qsizetype at = 0;
                const auto next = [&]() {
                    while (at < lines.size() && lines[at].trimmed().isEmpty())
                        ++at;
                    return at < lines.size() ? lines[at++].trimmed() : QString();
                };
                const int count = next().toInt();
                for (int f = 0; f < count && effect.problem.isEmpty(); ++f) {
                    const QString name = next();
                    const int points = next().toInt();
                    LensStretchEffect::Feature kept{name, intensities.value(name, 1), QList<QVector3D>(effect.moves.size())};
                    if (points != effect.moves.size()) {
                        effect.problem = QStringLiteral("A stretch feature has %1 points, not 115.").arg(points);
                        break;
                    }
                    for (int i = 0; i < points; ++i) {
                        const QStringList values = next().split(' ', Qt::SkipEmptyParts);
                        if (values.size() != 5 || values[0].toInt() != i) {
                            effect.problem = QStringLiteral("A stretch feature's points are not in order.");
                            break;
                        }
                        kept.moves[i] = QVector3D(values[2].toFloat(), values[3].toFloat(), values[4].toFloat());
                        effect.moves[i] += kept.moves[i] * float(kept.intensity);
                        if (values[1].toDouble() > 0)
                            effect.control[i] = values[1].toDouble();
                    }
                    effect.features.append(kept);
                }
            }
            if (!effect.problem.isEmpty())
                effect.moves.clear();
            effects.insert(effect.component, effect);
        }
        collectStretches(group(object, "children"), effects);
    }
}

void collectBodyTracked(const QJsonArray &objects, const QHash<QString, QString> &assetTypes, bool tracked, QSet<QString> &components)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        bool here = tracked;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") == "Component.ObjectTracking3D" && field(component, "isenabled").value("value").toBool(true) &&
                assetTypes.value(value(group(component, "trackingAsset"), "uid")) == "Asset.BodyTrackingAsset")
                here = true;
            // The 2D tracker follows a hand, a pet or another object its model finds. None of those is tracked
            // here, and without one the original shows nothing of what the tracker carries (Lens 55773860888:
            // a picture under a hand tracker stays hidden; the pet template's trackers, label "pet", likewise).
            // SNAPCAM_OBJECT_TRACKING_HANDS_ONLY=1 keeps the older rule, which hid only what follows a hand.
            static const bool handsOnly = qEnvironmentVariableIntValue("SNAPCAM_OBJECT_TRACKING_HANDS_ONLY");
            if (value(component, "type") == "Component.ObjectTracking" && field(component, "isenabled").value("value").toBool(true) &&
                (!handsOnly || value(component, "attachObjectLabel") == "Hand"))
                here = true;
        }
        if (here)
            for (const auto &componentEntry : group(object, "components"))
                components.insert(value(componentEntry.toObject().value("children").toArray(), "uid"));
        collectBodyTracked(group(object, "children"), assetTypes, here, components);
    }
}

void collectInsets(const QJsonArray &objects, QHash<QString, LensInsetEffect> &effects)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") != "Component.FaceInsetVisual" || !field(component, "isenabled").value("value").toBool(true))
                continue;
            const auto inset = group(component, "faceinset");
            LensInsetEffect effect;
            effect.component = value(component, "uid");
            effect.object = value(object, "name");
            effect.objectUid = value(object, "uid");
            effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
            effect.faceIndex = field(component, "faceIndex").value("value").toInt(0);
            effect.region = field(component, "faceRegion").value("value").toInt(0);
            for (const auto &value : field(component, "faceRegionIndices").value("value").toArray())
                effect.outline.append(value.toInt());
            effect.subdivided = field(inset, "numSubdivided").value("value").toInt(64);
            effect.contraction = float(field(inset, "contraction").value("value").toDouble(0));
            effect.expansion = float(field(inset, "expansion").value("value").toDouble(0));
            effect.scaleFactor = float(field(inset, "scaleFactor").value("value").toDouble(13));
            effect.flipX = field(inset, "flipX").value("value").toBool(false);
            effect.flipY = field(inset, "flipY").value("value").toBool(false);
            effects.insert(effect.component, effect);
        }
        collectInsets(group(object, "children"), effects);
    }
}

void collectEyeColors(const QByteArray &zip, const Assets &assets, const QJsonArray &objects,
                      QHash<QString, QList<LensEyeColorEffect>> &effects)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") != "Component.EyeColorVisual" || !field(component, "isenabled").value("value").toBool(true))
                continue;
            const auto landmarks = group(component, "landmarks");
            for (const auto &slotEntry : group(component, "materials")) {
                const auto slot = slotEntry.toObject().value("children").toArray();
                const auto material = assets.byUid.value(value(group(slot, "material"), "uid"));
                if (value(material, "type") != "Asset.Material")
                    continue;
                LensEyeColorEffect effect;
                effect.component = value(component, "uid");
                effect.object = value(object, "name");
                effect.material = value(material, "name");
                effect.materialUid = value(material, "uid");
                effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
                effect.faceIndex = field(landmarks, "faceIndex").value("value").toInt(0);
                effect.eyeIndex = field(landmarks, "eyeIndex").value("value").toInt(2);
                effect.inner = float(field(landmarks, "internalContourRatio").value("value").toDouble(0.75));
                effect.outer = float(field(landmarks, "externalContourRatio").value("value").toDouble(0.98));
                for (const auto &passEntry : group(material, "passes")) {
                    GpuPass pass;
                    if (!resolvePass(zip, assets, passEntry.toObject().value("children").toArray(), pass, effect.problem)) {
                        effect.passes.clear();
                        break;
                    }
                    pass.label = effect.material + " (" + pass.label + ")";
                    effect.passes.append(pass);
                }
                effects[effect.component].append(effect);
            }
        }
        collectEyeColors(zip, assets, group(object, "children"), effects);
    }
}

bool readCoordinates(const QJsonArray &stored, FacePoints &points)
{
    if (stored.size() != int(points.size()))
        return false;
    for (int i = 0; i < stored.size(); ++i) {
        const auto pair = stored[i].toArray();
        if (pair.size() != 2)
            return false;
        points[i] = QPointF(pair[0].toDouble(), pair[1].toDouble());
    }
    return true;
}

// Face mask, face substitution and retouch visuals share the same landmark
// record and are all drawn over the tracked face mesh.
void collectFaces(const QByteArray &zip, const Assets &assets, const QJsonArray &objects, QList<LensFaceEffect> &effects)
{
    static const QStringList types{"Component.FaceMaskVisual", "Component.FaceSubVisual", "Component.RetouchVisual"};
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            const QString type = value(component, "type");
            if (!types.contains(type) || !field(component, "isenabled").value("value").toBool(true))
                continue;
            const auto landmarks = group(component, "landmarks");
            Overrides overrides;
            if (type == "Component.RetouchVisual") {
                for (const char *name : {"maskTexture", "lookupTexture"})
                    overrides.textures.insert(name, value(group(component, name), "uid"));
                for (const char *name : {"softSkinIntensity", "softSkinRadius", "sharpenEyeIntensity",
                                         "eyeWhiteningIntensity", "teethWhiteningIntensity"})
                    if (field(component, name).contains("value"))
                        overrides.floats.insert(name, float(field(component, name).value("value").toDouble()));
            }
            for (const auto &slotEntry : group(component, "materials")) {
                const auto slot = slotEntry.toObject().value("children").toArray();
                const auto material = assets.byUid.value(value(group(slot, "material"), "uid"));
                if (value(material, "type") != "Asset.Material")
                    continue;
                LensFaceEffect effect;
                effect.component = value(component, "uid");
                effect.type = type;
                effect.object = value(object, "name");
                effect.material = value(material, "name");
                effect.materialUid = value(material, "uid");
                effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
                effect.faceIndex = field(landmarks, "faceIndex").value("value").toInt(-1);
                effect.drawMouth = field(landmarks, "drawMouth").value("value").toBool(false);
                if (field(landmarks, "useOriginalTextureCoords").value("value").toBool(false))
                    effect.originalFaceIndex = field(landmarks, "originalFaceIndex").value("value").toInt(-1);
                const int renderSpace = field(component, "renderSpace").value("value").toInt(3);
                if (renderSpace != 3 && renderSpace != 1)
                    effect.problem = QStringLiteral("Render space %1 is not supported for face visuals.")
                                         .arg(field(component, "renderSpace").value("value").toInt());
                else if (effect.faceIndex < 0 || !field(landmarks, "useStandardIndices").value("value").toBool(false))
                    effect.problem = QStringLiteral("The face visual does not use the standard face mesh.");
                else {
                    // Older scenes keep the texture coordinates in a text file of the archive
                    // ("u v" a line) and may leave the mask's out: then they are the same.
                    bool haveTexture = readCoordinates(field(landmarks, "texCoords").value("value").toArray(), effect.texCoords);
                    const QString fileName = field(landmarks, "texCoordsFileName").value("value").toString();
                    if (!haveTexture && !fileName.isEmpty()) {
                        const QList<QByteArray> lines = archiveMember(zip, memberName(fileName), 64 * 1024).split('\n');
                        int count = 0;
                        for (const QByteArray &line : lines) {
                            const QList<QByteArray> pair = line.simplified().split(' ');
                            bool okU = false, okV = false;
                            const double u = pair.value(0).toDouble(&okU), v = pair.value(1).toDouble(&okV);
                            if (pair.size() != 2 || !okU || !okV)
                                continue;
                            if (count < int(effect.texCoords.size()))
                                effect.texCoords[size_t(count)] = QPointF(u, v);
                            ++count;
                        }
                        haveTexture = count == int(effect.texCoords.size());
                    }
                    bool haveMask = readCoordinates(field(landmarks, "maskCoords").value("value").toArray(), effect.maskCoords);
                    if (!haveMask && haveTexture && !field(landmarks, "maskCoords").value("value").isArray()) {
                        effect.maskCoords = effect.texCoords;
                        haveMask = true;
                    }
                    if (!haveTexture || !haveMask)
                        effect.problem = QStringLiteral("Expected 75 texture and mask coordinates.");
                }
                for (const auto &passEntry : group(material, "passes")) {
                    if (!effect.problem.isEmpty())
                        break;
                    GpuPass pass;
                    if (!resolvePass(zip, assets, passEntry.toObject().value("children").toArray(), pass, effect.problem,
                                     overrides)) {
                        effect.passes.clear();
                        break;
                    }
                    pass.label = effect.material + " (" + pass.label + ")";
                    effect.passes.append(pass);
                }
                effects.append(effect);
            }
        }
        collectFaces(zip, assets, group(object, "children"), effects);
    }
}

// `parent` is the screen rectangle of the nearest ancestor chain of
// ScreenTransforms, or null when an ancestor broke the chain.
// `unit` is how much of the screen one unit of a ScreenTransform offset is, in
// clip units across and up; null when the camera above does not say.
// The pass a text's picture is drawn with: the picture as it is, in the engine's own shader form.
QByteArray lensTextShader()
{
    return QByteArrayLiteral("#define SC_USE_USER_DEFINED_VS_MAIN\n"
                             "#include <std.glsl>\n#include <std_vs.glsl>\n#include <std_fs.glsl>\n"
                             "uniform sampler2D baseTex;\n"
                             "#ifdef VERTEX_SHADER\n"
                             "void main(){\n\tsc_Vertex_t v=sc_LoadVertexAttributes();\n\tsc_ProcessVertex(v);\n}\n"
                             "#endif\n"
                             "#ifdef FRAGMENT_SHADER\n"
                             "void main(){\n\tgl_FragColor=texture2D(baseTex,varTex0);\n}\n"
                             "#endif\n");
}

void collectImages(const QByteArray &zip, const Assets &assets, const QJsonArray &objects, const QRectF &parent,
                   bool inScreen, bool atRoot, QList<LensImageEffect> &effects, QSizeF unit = {})
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        QJsonArray transform;
        bool roundButton = false;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") == "Component.ScreenTransform")
                transform = component;
            // Region type 4 is the phone app's round capture button. The desktop client has none and
            // shows nothing of what is placed in it: buttons a script turns on under such a region
            // are absent from the original's picture (Lens 62273670876, the one capture of this).
            if (value(component, "type") == "Component.ScreenRegionComponent" && field(component, "isenabled").value("value").toBool(true) &&
                field(component, "screenRegionType").value("value").toInt(0) == 4)
                roundButton = true;
        }
        if (roundButton)
            continue;
        // Offsets are in the units of the orthographic camera the transforms hang
        // under: its `size` is the screen's height, and the width follows the
        // picture's shape (16:9 here, the engine's output). Seen on Lens
        // 52898210875: size 20, offsets of 10 and 17.78 on full-screen anchors.
        if (atRoot) {
            unit = {};
            for (const auto &componentEntry : group(object, "components")) {
                const auto component = componentEntry.toObject().value("children").toArray();
                const double size = field(component, "size").value("value").toDouble(0);
                if (value(component, "type") == "Component.Camera" && field(component, "cameratype").value("value").toInt(0) == 1 && size > 0)
                    unit = QSizeF(2 / (size * 16.0 / 9.0), 2 / size);
            }
        }
        // A root object (the camera) spans the screen. Below it, the chain of ScreenTransforms must be unbroken.
        QRectF rect = parent;
        bool screen = inScreen && (atRoot || !transform.isEmpty());
        QString problem;
        double ownRotation = 0;
        QSizeF ownScale(1, 1);
        if (!transform.isEmpty() && screen) {
            const auto anchors = group(transform, "anchors"), offsets = group(transform, "offsets");
            const auto number = [](const QJsonArray &from, const char *name) {
                return field(from, name).value("value").toDouble();
            };
            bool shifted = false;
            for (const char *side : {"left", "right", "bottom", "top"})
                shifted = shifted || std::abs(number(offsets, side)) > 1e-6;
            if (shifted && unit.isEmpty())
                problem = QStringLiteral("ScreenTransform offsets are not supported without an orthographic camera.");
            // The transform's own turn (about the view axis) and scale act about the
            // rectangle's middle. The scale is carried down to the objects below it
            // (a popup's fill shrinks with the popup); the turn is not.
            const auto turn = field(transform, "rotatequat").value("value").toArray();
            const auto scale = field(transform, "scale").value("value").toArray();
            if (turn.size() == 4 && (std::abs(turn.at(0).toDouble()) > 1e-4 || std::abs(turn.at(1).toDouble()) > 1e-4))
                problem = QStringLiteral("A ScreenTransform turned out of the screen's plane is not supported.");
            else if (turn.size() == 4)
                ownRotation = 2 * std::atan2(turn.at(2).toDouble(), turn.at(3).toDouble());
            if (scale.size() >= 2) {
                // A stored null is a scale that was never set (a tween's first value):
                // it means zero here, not the default one (Lens 53372960875's popup).
                const auto side = [](const QJsonValue &value) { return value.isNull() ? 0.0 : value.toDouble(1); };
                ownScale = QSizeF(side(scale.at(0)), side(scale.at(1)));
            }
            rect = screenTransformRect(parent, number(anchors, "left"), number(anchors, "right"),
                                       number(anchors, "bottom"), number(anchors, "top"));
            if (shifted && !unit.isEmpty()) {
                // The rectangle's y runs up: its top() is the lower edge.
                const double left = rect.left() + number(offsets, "left") * unit.width(),
                             right = rect.right() + number(offsets, "right") * unit.width(),
                             bottom = rect.top() + number(offsets, "bottom") * unit.height(),
                             top = rect.bottom() + number(offsets, "top") * unit.height();
                rect = QRectF(QPointF(left, bottom), QPointF(right, top));
            }
            if (qEnvironmentVariableIsSet("SNAPCAM_UI_REPORT"))
                fprintf(stderr, "ui %s scale(%.3f %.3f) rect(%.3f %.3f %.3f %.3f)\n", qPrintable(value(object, "name")),
                        ownScale.width(), ownScale.height(), rect.left(), rect.right(), rect.bottom(), rect.top());
        }
        // A rectangle scaled to nothing hides its object and everything below it, however
        // the children's own anchors and offsets would place them (a popup shrunk to zero).
        if (!transform.isEmpty() && screen && (ownScale.width() == 0 || ownScale.height() == 0))
            continue;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") != "Component.Image" || transform.isEmpty() || !screen ||
                !field(component, "isenabled").value("value").toBool(true))
                continue;
            for (const auto &slotEntry : group(component, "materials")) {
                const auto slot = slotEntry.toObject().value("children").toArray();
                const auto material = assets.byUid.value(value(group(slot, "material"), "uid"));
                if (value(material, "type") != "Asset.Material")
                    continue;
                LensImageEffect effect;
                effect.component = value(component, "uid");
                effect.object = value(object, "name");
                effect.material = value(material, "name");
                effect.materialUid = value(material, "uid");
                effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
                effect.rect = QRectF(rect.center().x() - rect.width() * ownScale.width() / 2, rect.center().y() - rect.height() * ownScale.height() / 2,
                                     rect.width() * ownScale.width(), rect.height() * ownScale.height());
                effect.rotation = ownRotation;
                effect.flipX = field(component, "flipX").value("value").toBool(false);
                effect.flipY = field(component, "flipY").value("value").toBool(false);
                effect.problem = problem;
                // A RectangleSetter beside it with a face's crop texture lays the rectangle over that crop.
                for (const auto &otherEntry : group(object, "components")) {
                    const auto other = otherEntry.toObject().value("children").toArray();
                    if (value(other, "type") != "Component.RectangleSetter" || !field(other, "isenabled").value("value").toBool(true))
                        continue;
                    const auto cropProvider = group(assets.byUid.value(value(group(other, "cropTexture"), "uid")), "provider");
                    if (value(cropProvider, "type") != "Provider.FaceCropTextureProvider")
                        continue;
                    effect.cropFace = field(cropProvider, "faceIndex").value("value").toInt(0);
                    effect.cropScale = field(cropProvider, "textureScale").value("value").toArray().at(0).toDouble(1.25);
                    effect.cropMouthWeight = field(cropProvider, "ahqFCMW").value("value").toDouble(0.1);
                }
                // Laid over a crop square, the picture fills the square whatever the mode.
                const int stretch = effect.cropFace >= 0 ? 2 : field(component, "stretchMode").value("value").toInt(0);
                for (const auto &passEntry : group(material, "passes")) {
                    if (!effect.problem.isEmpty())
                        break;
                    GpuPass pass;
                    if (!resolvePass(zip, assets, passEntry.toObject().value("children").toArray(), pass, effect.problem)) {
                        effect.passes.clear();
                        break;
                    }
                    // Modes other than stretch (2) keep the texture's shape. That only equals
                    // stretching when a frame-sized texture fills the whole screen.
                    const bool frameSized = std::all_of(pass.textures.cbegin(), pass.textures.cend(), [](const GpuTexture &t) {
                        return t.source != GpuTexture::Source::Image;
                    });
                    const bool fullScreen = std::abs(rect.left() + 1) < 1e-6 && std::abs(rect.right() - 1) < 1e-6 &&
                                            std::abs(rect.top() + 1) < 1e-6 && std::abs(rect.bottom() - 1) < 1e-6;
                    // Modes 0 and 1 with a picture of its own: the picture covers the
                    // rectangle or fits inside it (imageMesh does it from the picture's size).
                    QSize pictureSize;
                    for (const auto &texture : std::as_const(pass.textures))
                        if (texture.name == "baseTex" && texture.source == GpuTexture::Source::Image) {
                            pictureSize = texture.compressedLevels.isEmpty() ? texture.image.size() : texture.compressedSize;
                            // One frame of an animated picture, not its whole sheet.
                            if (!texture.region.isEmpty())
                                pictureSize = QSize(qRound(pictureSize.width() * texture.region.width()),
                                                    qRound(pictureSize.height() * texture.region.height()));
                        }
                    if (stretch == 5) {
                        // Mode 5 ("FillAndCut") covers the rectangle like 1 and is cut off at its edges
                        // (imageMesh). A frame-sized texture has the frame's shape, whatever size its
                        // render target states: the original shows the middle half of a 16:9 picture,
                        // unstretched, in each half of a split screen whose targets state 900x1600
                        // and 720x1280 (Lens 62273670876, 1.6 levels from that band of the source).
                        effect.textureStretch = stretch;
                        effect.textureSize = pictureSize;
                    } else if ((stretch == 0 || stretch == 1 || stretch == 3 || stretch == 4) && !pictureSize.isEmpty()) {
                        // Mode 0 ("Fit") keeps the picture inside the rectangle, 1 ("Fill") covers
                        // it, as for sprites; 3 ("FitHeight") and 4 ("FitWidth") size it by one
                        // side and let the other overflow. Two captures: a hint picture stored
                        // with 0 sits inside its rectangle (Lens 33283320876), and a background
                        // whose script asks for Fill covers the screen (Lens 45383910885, 3.3
                        // against the original; 70.3 when fitted).
                        effect.textureStretch = stretch;
                        effect.textureSize = pictureSize;
                    }
                    // A pass with no texture at all has nothing to keep the shape of.
                    else if (stretch != 2 && !(frameSized && fullScreen) && !pass.textures.isEmpty()) {
                        effect.problem = QStringLiteral("Image stretch mode %1 is not supported.").arg(stretch);
                        effect.passes.clear();
                        break;
                    }
                    pass.label = effect.material + " (" + pass.label + ")";
                    effect.passes.append(pass);
                }
                effects.append(effect);
            }
        }
        // A text under a ScreenTransform: laid out into a picture of its own (lenstext.cpp) and
        // drawn like an Image, over the part of the screen its letters cover.
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") != "Component.Text" || transform.isEmpty() || !screen ||
                !field(component, "isenabled").value("value").toBool(true))
                continue;
            const auto colorOf = [](const QJsonArray &fill) {
                const auto c = field(fill, "color").value("value").toArray();
                return c.size() == 4 ? QColor::fromRgbF(float(std::clamp(c.at(0).toDouble(), 0.0, 1.0)), float(std::clamp(c.at(1).toDouble(), 0.0, 1.0)),
                                                        float(std::clamp(c.at(2).toDouble(), 0.0, 1.0)), float(std::clamp(c.at(3).toDouble(), 0.0, 1.0)))
                                     : QColor(Qt::white);
            };
            LensTextStyle style;
            style.text = field(component, "text").value("value").toString();
            style.size = field(component, "size").value("value").toDouble(48);
            style.fill = colorOf(group(component, "textFill"));
            style.horizontalAlignment = field(component, "horizontalAlignment").value("value").toInt(1);
            style.verticalAlignment = field(component, "verticalAlignment").value("value").toInt(1);
            style.horizontalOverflow = field(component, "horizontalOverflow").value("value").toInt(0);
            style.verticalOverflow = field(component, "verticalOverflow").value("value").toInt(0);
            style.letterSpacing = field(component, "letterSpacing").value("value").toDouble(0);
            const auto outline = group(component, "outlineSettings"), shadow = group(component, "dropshadowSettings"),
                       background = group(component, "backgroundSettings");
            style.outline = field(outline, "enabled").value("value").toBool(false);
            style.outlineSize = field(outline, "size").value("value").toDouble(0);
            style.outlineColor = colorOf(group(outline, "fill"));
            style.shadow = field(shadow, "enabled").value("value").toBool(false);
            const auto offset = field(shadow, "offset").value("value").toArray();
            style.shadowOffset = QPointF(offset.at(0).toDouble(0), offset.at(1).toDouble(0));
            style.shadowColor = colorOf(group(shadow, "fill"));
            style.background = field(background, "enabled").value("value").toBool(false);
            style.backgroundColor = colorOf(group(background, "fill"));
            const auto fontAsset = assets.byUid.value(value(group(component, "font"), "uid"));
            const QString fontPath = value(group(group(fontAsset, "provider"), "fileinfo"), "path");
            if (!fontPath.isEmpty())
                style.font = archiveMember(zip, fontPath.toUtf8(), 32 * 1024 * 1024);
            LensImageEffect effect;
            effect.component = value(component, "uid");
            effect.object = value(object, "name");
            effect.material = QStringLiteral("Text");
            effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
            effect.rotation = ownRotation;
            effect.problem = problem;
            const QRectF scaled(rect.center().x() - rect.width() * ownScale.width() / 2, rect.center().y() - rect.height() * ownScale.height() / 2,
                                rect.width() * ownScale.width(), rect.height() * ownScale.height());
            // Laid out for the engine's 16:9 picture; the rectangle is in clip units, so it holds at any size.
            const LensTextPicture picture = drawLensText(style, scaled, QSize(1280, 720));
            if (picture.image.isNull())
                continue; // nothing to show: an empty text, or one wholly clear
            effect.rect = picture.rect;
            if (effect.problem.isEmpty()) {
                GpuPass pass;
                pass.label = QStringLiteral("Text (%1)").arg(effect.object);
                pass.shader = lensTextShader();
                pass.blendMode = 4; // the picture's colours are already multiplied by its alpha
                GpuTexture texture;
                texture.name = QStringLiteral("baseTex");
                texture.image = picture.image;
                texture.filter = 1;
                pass.textures.append(texture);
                effect.passes.append(pass);
            }
            effects.append(effect);
        }
        // A sprite with a SpriteAligner is placed on screen by the aligner alone:
        // bindingPoint is its center and relativeSize its half-size, both in
        // clip units (size 1 covers the screen).
        QJsonArray aligner;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") == "Component.SpriteAligner" && field(component, "isenabled").value("value").toBool(true))
                aligner = component;
        }
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (value(component, "type") != "Component.SpriteVisual" || aligner.isEmpty() ||
                !field(component, "isenabled").value("value").toBool(true))
                continue;
            const auto center = field(aligner, "bindingPoint").value("value").toArray();
            const auto half = field(aligner, "relativeSize").value("value").toArray();
            const auto plane = group(component, "proceduralPlane");
            for (const auto &slotEntry : group(component, "materials")) {
                const auto slot = slotEntry.toObject().value("children").toArray();
                const auto material = assets.byUid.value(value(group(slot, "material"), "uid"));
                if (value(material, "type") != "Asset.Material")
                    continue;
                LensImageEffect effect;
                effect.component = value(component, "uid");
                effect.object = value(object, "name");
                effect.material = value(material, "name");
                effect.materialUid = value(material, "uid");
                effect.renderOrder = field(component, "renderorder").value("value").toInt(0);
                effect.flipX = field(plane, "flipX").value("value").toBool(false);
                effect.flipY = field(plane, "flipY").value("value").toBool(false);
                effect.textureStretch = field(plane, "textureStretchMode").value("value").toInt(2);
                // The object's own turn about the view axis turns the sprite about its middle
                // (Lens 49171090876: two strips of fire stood upright at the sides this way).
                const auto turn = field(object, "rotation").value("value").toArray();
                // A tilt of under a degree is an editor's rounding (Lens 36120220926's blur sprite: a tenth of one).
                if (turn.size() == 4 && (std::abs(turn.at(0).toDouble()) > 0.008 || std::abs(turn.at(1).toDouble()) > 0.008))
                    effect.problem = QStringLiteral("A sprite turned out of the screen's plane is not supported.");
                else if (turn.size() == 4)
                    effect.rotation = 2 * std::atan2(turn.at(2).toDouble(), turn.at(3).toDouble());
                if (!effect.problem.isEmpty())
                    ;
                else if (center.size() != 2 || half.size() != 2 || field(aligner, "spriteAlignerBehavior").value("value").toInt(1) != 1)
                    effect.problem = QStringLiteral("This SpriteAligner setup is not supported.");
                else
                    effect.rect = QRectF(QPointF(center.at(0).toDouble() - half.at(0).toDouble(),
                                                 center.at(1).toDouble() - half.at(1).toDouble()),
                                         QPointF(center.at(0).toDouble() + half.at(0).toDouble(),
                                                 center.at(1).toDouble() + half.at(1).toDouble()));
                // The plane's pivot is the point of the rectangle that sits on the binding point, from (-1, -1)
                // at its lower left to (1, 1): Lens 28788907228 hangs four half-size copies of the camera
                // picture from the middle of the screen by their corners.
                if (effect.problem.isEmpty()) {
                    const auto pivot = field(plane, "pivot").value("value").toArray();
                    effect.rect.translate(-pivot.at(0).toDouble(0) * half.at(0).toDouble(), -pivot.at(1).toDouble(0) * half.at(1).toDouble());
                }
                for (const auto &passEntry : group(material, "passes")) {
                    if (!effect.problem.isEmpty())
                        break;
                    GpuPass pass;
                    if (!resolvePass(zip, assets, passEntry.toObject().value("children").toArray(), pass, effect.problem)) {
                        effect.passes.clear();
                        break;
                    }
                    for (const auto &texture : std::as_const(pass.textures)) {
                        if (texture.name == "baseTex" && texture.source == GpuTexture::Source::Image)
                            effect.textureSize = texture.compressedLevels.isEmpty() ? texture.image.size() : texture.compressedSize;
                    }
                    pass.label = effect.material + " (" + pass.label + ")";
                    effect.passes.append(pass);
                }
                effects.append(effect);
            }
        }
        // Below a scaled ScreenTransform, objects sit in the scaled rectangle.
        QRectF below = rect;
        if (ownScale.width() != 1 || ownScale.height() != 1)
            below = QRectF(rect.center().x() - rect.width() * ownScale.width() / 2,
                           rect.center().y() - rect.height() * ownScale.height() / 2,
                           rect.width() * ownScale.width(), rect.height() * ownScale.height());
        collectImages(zip, assets, group(object, "children"), below, screen, false, effects, unit);
    }
}

// Returns the scene objects with script-assigned enabled states and camera
// masks written into the records, so the render plan and the resolvers all see them.
// The scene's objects with the material of some visuals replaced (the first
// material slot, as `mainMaterial` sets it).
QJsonArray withComponentMaterials(const QJsonArray &objects, const QHash<QString, QString> &materials,
                                  const QHash<QString, int> &stretch)
{
    QJsonArray result;
    for (const auto &entry : objects) {
        QJsonObject object = entry.toObject();
        QJsonArray fields = object.value("children").toArray();
        for (qsizetype i = 0; i < fields.size(); ++i) {
            QJsonObject node = fields.at(i).toObject();
            if (node.value("name") == "children") {
                node.insert("children", withComponentMaterials(node.value("children").toArray(), materials, stretch));
                fields.replace(i, node);
            } else if (node.value("name") == "components") {
                QJsonArray components = node.value("children").toArray();
                for (qsizetype c = 0; c < components.size(); ++c) {
                    QJsonObject component = components.at(c).toObject();
                    QJsonArray componentFields = component.value("children").toArray();
                    const QString uid = value(componentFields, "uid");
                    if (stretch.contains(uid)) {
                        for (qsizetype f = componentFields.size() - 1; f >= 0; --f)
                            if (componentFields.at(f).toObject().value("name") == "stretchMode")
                                componentFields.removeAt(f);
                        componentFields.append(QJsonObject{{"name", "stretchMode"}, {"value", stretch.value(uid)}});
                        component.insert("children", componentFields);
                        components.replace(c, component);
                    }
                    if (!materials.contains(uid))
                        continue;
                    const QJsonObject slot{{"children", QJsonArray{QJsonObject{
                                                            {"name", "material"},
                                                            {"children", QJsonArray{QJsonObject{{"name", "uid"}, {"value", materials.value(uid)}}}}}}}};
                    bool found = false;
                    for (qsizetype f = 0; f < componentFields.size(); ++f) {
                        QJsonObject list = componentFields.at(f).toObject();
                        if (list.value("name") != "materials")
                            continue;
                        QJsonArray entries = list.value("children").toArray();
                        if (entries.isEmpty())
                            entries.append(slot);
                        else
                            entries.replace(0, slot);
                        list.insert("children", entries);
                        componentFields.replace(f, list);
                        found = true;
                    }
                    if (!found)
                        componentFields.append(QJsonObject{{"name", "materials"}, {"children", QJsonArray{slot}}});
                    component.insert("children", componentFields);
                    components.replace(c, component);
                }
                node.insert("children", components);
                fields.replace(i, node);
            }
        }
        object.insert("children", fields);
        result.append(object);
    }
    return result;
}

// The scene's assets with the texture of some material slots replaced (first pass).
QJsonArray withMaterialTextures(const QJsonArray &original, const QHash<QString, QHash<QString, QString>> &textures,
                                const QList<std::pair<QString, QString>> &clones)
{
    // Copies first, each under its new UID, so that textures set on a copy find it.
    QJsonArray assets = original;
    for (const auto &clone : clones) {
        for (qsizetype i = 0; i < assets.size(); ++i) {
            QJsonObject asset = assets.at(i).toObject();
            QJsonArray fields = asset.value("children").toArray();
            if (value(fields, "uid") != clone.second)
                continue;
            for (qsizetype f = 0; f < fields.size(); ++f) {
                QJsonObject node = fields.at(f).toObject();
                if (node.value("name") == "uid") {
                    node.insert("value", clone.first);
                    fields.replace(f, node);
                }
            }
            asset.insert("children", fields);
            assets.append(asset);
            break;
        }
    }
    QJsonArray result;
    for (const auto &entry : assets) {
        QJsonObject asset = entry.toObject();
        QJsonArray fields = asset.value("children").toArray();
        const QString uid = value(fields, "uid");
        if (textures.contains(uid)) {
            const auto &wanted = textures[uid];
            for (qsizetype i = 0; i < fields.size(); ++i) {
                QJsonObject passes = fields.at(i).toObject();
                QJsonArray list = passes.value("children").toArray();
                if (passes.value("name") != "passes" || list.isEmpty())
                    continue;
                QJsonObject pass = list.at(0).toObject();
                QJsonArray passFields = pass.value("children").toArray();
                for (qsizetype f = 0; f < passFields.size(); ++f) {
                    QJsonObject properties = passFields.at(f).toObject();
                    if (properties.value("name") != "properties")
                        continue;
                    QJsonArray propertyList = properties.value("children").toArray();
                    for (qsizetype k = 0; k < propertyList.size(); ++k) {
                        QJsonObject property = propertyList.at(k).toObject();
                        QJsonArray propertyFields = property.value("children").toArray();
                        const QString name = value(propertyFields, "name");
                        if (value(propertyFields, "type") != "texture" || !wanted.contains(name))
                            continue;
                        for (qsizetype v = propertyFields.size() - 1; v >= 0; --v)
                            if (propertyFields.at(v).toObject().value("name") == "value")
                                propertyFields.removeAt(v);
                        propertyFields.append(QJsonObject{{"name", "value"},
                                                          {"children", QJsonArray{QJsonObject{{"name", "uid"}, {"value", wanted.value(name)}}}}});
                        property.insert("children", propertyFields);
                        propertyList.replace(k, property);
                    }
                    properties.insert("children", propertyList);
                    passFields.replace(f, properties);
                }
                pass.insert("children", passFields);
                list.replace(0, pass);
                passes.insert("children", list);
                fields.replace(i, passes);
            }
            asset.insert("children", fields);
        }
        result.append(asset);
    }
    return result;
}

QJsonArray withEnabledStates(const QJsonArray &objects, const QHash<QString, bool> &states,
                             const QHash<QString, QString> &masks)
{
    const auto patched = [&](const QJsonObject &entry, const char *flag) {
        QJsonArray fields = entry.value("children").toArray();
        const QString uid = value(fields, "uid");
        if (masks.contains(uid)) {
            for (qsizetype i = fields.size() - 1; i >= 0; --i)
                if (fields.at(i).toObject().value("name") == "maskTexture")
                    fields.removeAt(i);
            fields.append(QJsonObject{{"name", "maskTexture"},
                                      {"children", QJsonArray{QJsonObject{{"name", "uid"}, {"value", masks.value(uid)}}}}});
        }
        if (!states.contains(uid)) {
            QJsonObject result = entry;
            result.insert("children", fields);
            return result;
        }
        bool found = false;
        for (qsizetype i = 0; i < fields.size(); ++i) {
            auto node = fields.at(i).toObject();
            if (node.value("name") == flag) {
                node.insert("value", states.value(uid));
                fields.replace(i, node);
                found = true;
            }
        }
        if (!found)
            fields.append(QJsonObject{{"name", flag}, {"value", states.value(uid)}});
        QJsonObject result = entry;
        result.insert("children", fields);
        return result;
    };
    QJsonArray result;
    for (const auto &entry : objects) {
        QJsonObject object = patched(entry.toObject(), "isuserenabled");
        QJsonArray fields = object.value("children").toArray();
        for (qsizetype i = 0; i < fields.size(); ++i) {
            auto node = fields.at(i).toObject();
            if (node.value("name") == "components") {
                QJsonArray components;
                for (const auto &component : node.value("children").toArray())
                    components.append(patched(component.toObject(), "isenabled"));
                node.insert("children", components);
                fields.replace(i, node);
            } else if (node.value("name") == "children") {
                node.insert("children", withEnabledStates(node.value("children").toArray(), states, masks));
                fields.replace(i, node);
            }
        }
        object.insert("children", fields);
        result.append(object);
    }
    return result;
}

// The scene's objects with what scripts made and set (LensSceneWrites::made and ::fields) put in.
// A Lens's own on-screen hints ("find a pet", "show your hand", "look around"): a picture and words in the
// middle of the frame that the Lens takes away once it has found what it tracks. This engine tracks faces
// only, so such a hint would stay for good, and a desktop has no one to prompt. Objects named as hints
// in the usual templates are switched off, with everything under them. SNAPCAM_SHOW_HINTS=1 keeps them,
// as the original client does.
// The same goes for a Lens's touch controls from the usual template (a "UI Panel" with a colour picker
// and its button on Lens 53372960875): made for a finger on a phone, they sit on the picture and do
// nothing here.
bool isHintObject(const QString &name)
{
    // A Lens's touch controls (a "UI Panel" with a colour picker) are not hints: the
    // original desktop client draws them (Lens 53372960875's hue bar is in its picture),
    // and drawing them is what the scripts that move them are for.
    return name.endsWith(" Hint") || name == "TrackingHint" || name == "Hint";
}

QJsonArray withoutHints(const QJsonArray &objects, int *hidden)
{
    QJsonArray out;
    for (const auto &entry : objects) {
        QJsonObject object = entry.toObject();
        QJsonArray fields = object.value("children").toArray();
        const bool hint = isHintObject(value(fields, "name")) && field(fields, "isuserenabled").value("value").toBool(true);
        bool flagged = false;
        for (qsizetype i = 0; i < fields.size(); ++i) {
            QJsonObject node = fields.at(i).toObject();
            if (hint && node.value("name") == "isuserenabled") {
                node.insert("value", false);
                fields.replace(i, node);
                flagged = true;
            } else if (!hint && node.value("name") == "children") {
                node.insert("children", withoutHints(node.value("children").toArray(), hidden));
                fields.replace(i, node);
            }
        }
        if (hint && !flagged)
            fields.append(QJsonObject{{"name", "isuserenabled"}, {"value", false}});
        if (hint && hidden)
            ++*hidden;
        object.insert("children", fields);
        out.append(object);
    }
    return out;
}

// The scene object with this UID, anywhere in `objects`; empty when there is none.
QJsonObject sceneObjectByUid(const QJsonArray &objects, const QString &uid)
{
    for (const auto &entry : objects) {
        const QJsonArray fields = entry.toObject().value("children").toArray();
        if (value(fields, "uid") == uid)
            return entry.toObject();
        const QJsonObject below = sceneObjectByUid(group(fields, "children"), uid);
        if (!below.isEmpty())
            return below;
    }
    return {};
}

// A copy of a stored value in which every UID of the copied subtree is the copy's own, so
// that what points inside the subtree (a script's input, a LookAt's target) points inside the copy.
QJsonValue withCopiedUids(const QJsonValue &stored, const QHash<QString, QString> &uids)
{
    if (stored.isString()) {
        const auto found = uids.constFind(stored.toString());
        return found == uids.constEnd() ? stored : QJsonValue(*found);
    }
    if (stored.isArray()) {
        QJsonArray out;
        for (const auto &entry : stored.toArray())
            out.append(withCopiedUids(entry, uids));
        return out;
    }
    if (stored.isObject()) {
        QJsonObject out = stored.toObject();
        for (const char *key : {"value", "children"})
            if (out.contains(QLatin1String(key)))
                out.insert(QLatin1String(key), withCopiedUids(out.value(QLatin1String(key)), uids));
        return out;
    }
    return stored;
}

// An object or component of a copy that the script host gave no UID of its own gets one from
// the copy's root, so that no two things in the scene share a UID.
QJsonObject withOwnUids(QJsonObject object, const QString &root, const QSet<QString> &given)
{
    QJsonArray fields = object.value("children").toArray();
    for (qsizetype i = 0; i < fields.size(); ++i) {
        QJsonObject node = fields.at(i).toObject();
        const QString name = node.value("name").toString();
        if (name == "uid" && !given.contains(node.value("value").toString())) {
            node.insert("value", root + '/' + node.value("value").toString());
            fields.replace(i, node);
        } else if (name == "components" || name == "children") {
            QJsonArray below;
            for (const auto &entry : node.value("children").toArray())
                below.append(withOwnUids(entry.toObject(), root, given));
            node.insert("children", below);
            fields.replace(i, node);
        }
    }
    object.insert("children", fields);
    return object;
}

// `objects` with `added` as the last child of the object `owner`. `placed` says whether the owner was found.
QJsonArray withChild(const QJsonArray &objects, const QString &owner, const QJsonObject &added, bool &placed)
{
    QJsonArray out;
    for (const auto &entry : objects) {
        QJsonObject object = entry.toObject();
        if (!placed) {
            QJsonArray fields = object.value("children").toArray();
            const bool here = value(fields, "uid") == owner;
            bool hasChildren = false;
            for (qsizetype i = 0; i < fields.size() && !placed; ++i) {
                QJsonObject node = fields.at(i).toObject();
                if (node.value("name") != "children")
                    continue;
                hasChildren = true;
                QJsonArray below = node.value("children").toArray();
                if (here) {
                    below.append(added);
                    placed = true;
                } else {
                    below = withChild(below, owner, added, placed);
                }
                node.insert("children", below);
                fields.replace(i, node);
            }
            if (here && !hasChildren) {
                fields.append(QJsonObject{{"name", "children"}, {"children", QJsonArray{added}}});
                placed = true;
            }
            object.insert("children", fields);
        }
        out.append(object);
    }
    return out;
}

// The scene with the subtrees scripts copied: a scene object's (copyWholeHierarchy and the
// like) or a prefab asset's (instantiate). Each copy gets the UIDs the script host gave it and
// hangs under its owner, or at the top of the scene when the owner is not there. A copy of
// something the scene does not have is left out; its root is then made as an empty object.
QJsonArray withGrafts(QJsonArray records, const QByteArray &sceneTail, const LensSceneWrites &writes, QSet<QString> &grafted)
{
    qsizetype objectsAt = -1;
    QJsonArray objects, assets;
    for (qsizetype i = 0; i < records.size(); ++i) {
        const QJsonObject node = records.at(i).toObject();
        if (node.value("name") == "sceneobjects") {
            objectsAt = i;
            objects = node.value("children").toArray();
        } else if (node.value("name") == "assets") {
            assets = node.value("children").toArray();
        }
    }
    if (objectsAt < 0)
        return records;
    for (const auto &graft : writes.grafts) {
        QJsonObject source = sceneObjectByUid(objects, graft.source);
        if (source.isEmpty()) {
            for (const auto &entry : std::as_const(assets)) {
                const QJsonArray asset = entry.toObject().value("children").toArray();
                const QString type = value(asset, "type");
                if (value(asset, "uid") != graft.source || (type != "Asset.ObjectPrefab" && type != "Asset.Prefab"))
                    continue;
                QString problem;
                // The prefab's records lie in the scene's tail, which is all that is kept of the file.
                const QJsonArray fields = decodePrefabRecords(sceneTail, 0, field(asset, "data"), problem).value("records").toArray();
                if (!value(fields, "uid").isEmpty())
                    source = QJsonObject{{"name", ""}, {"children", fields}};
                break;
            }
        }
        if (source.isEmpty())
            continue;
        QHash<QString, QString> uids = graft.uids;
        uids.insert(value(source.value("children").toArray(), "uid"), graft.uid);
        const QList<QString> given = uids.values();
        const QJsonObject copy = withOwnUids(withCopiedUids(source, uids).toObject(), graft.uid, QSet<QString>(given.begin(), given.end()));
        bool placed = false;
        if (!graft.owner.isEmpty())
            objects = withChild(objects, graft.owner, copy, placed);
        if (!placed)
            objects.append(copy);
        grafted.insert(graft.uid);
    }
    QJsonObject node = records.at(objectsAt).toObject();
    node.insert("children", objects);
    records.replace(objectsAt, node);
    return records;
}

QJsonArray withSceneEdits(const QJsonArray &objects, const LensSceneWrites &writes, bool top, const QSet<QString> &grafted = {})
{
    const auto named = [](const QString &name, const QJsonValue &value) { return QJsonObject{{"name", name}, {"value", value}}; };
    // A field set by a script takes the stored field's place. A layer set as a number replaces the stored mask.
    const auto withFields = [&](QJsonArray fields, const QString &uid) {
        const QJsonObject set = writes.fields.value(uid);
        if (set.isEmpty())
            return fields;
        for (qsizetype i = fields.size() - 1; i >= 0; --i) {
            const QString name = fields.at(i).toObject().value("name").toString();
            if (set.contains(name) || (name == "layerV2" && (set.contains("layer") || set.contains("renderLayer"))))
                fields.removeAt(i);
        }
        for (auto it = set.constBegin(); it != set.constEnd(); ++it) {
            QJsonObject node = it.value().toObject();
            node.insert("name", it.key());
            fields.append(node);
        }
        return fields;
    };
    const auto madeComponents = [&](const QString &owner) {
        QJsonArray out;
        for (const auto &made : writes.made) {
            if (made.owner != owner || made.type == "SceneObject")
                continue;
            QJsonArray fields{named("uid", made.uid), named("type", made.type), named("name", made.name), named("isenabled", true)};
            out.append(QJsonObject{{"name", ""}, {"children", withFields(fields, made.uid)}});
        }
        return out;
    };
    QJsonArray result;
    for (const auto &entry : objects) {
        QJsonObject object = entry.toObject();
        QJsonArray fields = object.value("children").toArray();
        const QString uid = value(fields, "uid");
        for (qsizetype i = 0; i < fields.size(); ++i) {
            auto node = fields.at(i).toObject();
            if (node.value("name") == "components") {
                QJsonArray components;
                for (const auto &componentEntry : node.value("children").toArray()) {
                    QJsonObject component = componentEntry.toObject();
                    component.insert("children", withFields(component.value("children").toArray(), value(component.value("children").toArray(), "uid")));
                    components.append(component);
                }
                for (const auto &added : madeComponents(uid))
                    components.append(added);
                node.insert("children", components);
                fields.replace(i, node);
            } else if (node.value("name") == "children") {
                node.insert("children", withSceneEdits(node.value("children").toArray(), writes, false));
                fields.replace(i, node);
            }
        }
        object.insert("children", withFields(fields, uid));
        result.append(object);
    }
    if (top) {
        for (const auto &made : writes.made) {
            if (made.type != "SceneObject" || grafted.contains(made.uid)) // a copy's root is in the scene already
                continue;
            QJsonArray fields{named("uid", made.uid), named("type", "SceneObject"), named("name", made.name), named("layer", 1),
                              named("position", QJsonArray{0, 0, 0}), named("rotation", QJsonArray{0, 0, 0, 1}), named("scale", QJsonArray{1, 1, 1}),
                              named("isuserenabled", true), QJsonObject{{"name", "components"}, {"children", madeComponents(made.uid)}},
                              QJsonObject{{"name", "children"}, {"children", QJsonArray()}}};
            result.append(QJsonObject{{"name", ""}, {"children", withFields(fields, made.uid)}});
        }
    }
    return result;
}

// Objects scripts hung under another parent are taken out of the tree and put back where the
// script said, keeping their local transforms. One whose new parent is not in the scene
// (or lies below itself) goes to the top, so it is still drawn.
QJsonArray withParents(const QJsonArray &objects, const QHash<QString, QString> &parents)
{
    QHash<QString, QJsonObject> moved; // by UID
    QHash<QString, QStringList> under; // new parent's UID -> the moved objects, in scene order
    const std::function<QJsonArray(const QJsonArray &, const QString &)> take = [&](const QJsonArray &list, const QString &parent) {
        QJsonArray kept;
        for (const auto &entry : list) {
            QJsonObject object = entry.toObject();
            QJsonArray fields = object.value("children").toArray();
            const QString uid = value(fields, "uid");
            for (qsizetype i = 0; i < fields.size(); ++i) {
                auto node = fields.at(i).toObject();
                if (node.value("name") == "children") {
                    node.insert("children", take(node.value("children").toArray(), uid));
                    fields.replace(i, node);
                }
            }
            object.insert("children", fields);
            if (parents.contains(uid) && parents.value(uid) != parent) {
                moved.insert(uid, object);
                under[parents.value(uid)].append(uid);
            } else {
                kept.append(object);
            }
        }
        return kept;
    };
    QSet<QString> placed;
    const std::function<QJsonObject(QJsonObject)> give = [&](QJsonObject object) {
        QJsonArray fields = object.value("children").toArray();
        const QString uid = value(fields, "uid");
        qsizetype childrenAt = -1;
        for (qsizetype i = 0; i < fields.size(); ++i)
            if (fields.at(i).toObject().value("name") == "children")
                childrenAt = i;
        QJsonArray children = childrenAt >= 0 ? fields.at(childrenAt).toObject().value("children").toArray() : QJsonArray();
        for (qsizetype i = 0; i < children.size(); ++i)
            children.replace(i, give(children.at(i).toObject()));
        for (const QString &child : under.value(uid)) {
            if (placed.contains(child))
                continue;
            placed.insert(child);
            children.append(give(moved.value(child)));
        }
        if (childrenAt >= 0) {
            auto node = fields.at(childrenAt).toObject();
            node.insert("children", children);
            fields.replace(childrenAt, node);
        } else if (!children.isEmpty()) {
            fields.append(QJsonObject{{"name", "children"}, {"children", children}});
        }
        object.insert("children", fields);
        return object;
    };
    QJsonArray result;
    for (const auto &entry : take(objects, QString()))
        result.append(give(entry.toObject()));
    for (const QString &uid : under.value(QString())) {
        if (!placed.contains(uid)) {
            placed.insert(uid);
            result.append(give(moved.value(uid)));
        }
    }
    // Whatever found no parent, in a steady order.
    QStringList rest;
    for (auto it = moved.constBegin(); it != moved.constEnd(); ++it)
        if (!placed.contains(it.key()))
            rest.append(it.key());
    rest.sort();
    for (const QString &uid : rest) {
        if (!placed.contains(uid)) {
            placed.insert(uid);
            result.append(give(moved.value(uid)));
        }
    }
    return result;
}

bool readScene(const QByteArray &zip, QJsonArray &records, QList<LensPostEffect> &effects, QString &error,
               QList<LensFaceEffect> *faces = nullptr, double time = 0, QList<LensImageEffect> *images = nullptr,
               const QHash<QString, bool> &enabled = {}, const QHash<QString, QString> &cameraMasks = {},
               bool *animated = nullptr, LensResolveCache *cache = nullptr, QList<LensMeshEffect> *meshes = nullptr,
               LensLights *lights = nullptr, QHash<QString, LensCamera3D> *cameras = nullptr, LensRig *rig = nullptr,
               QHash<QString, QList<LensEyeColorEffect>> *eyeColors = nullptr, const LensSceneWrites &writes = {},
               QList<LensHeadBinding> *heads = nullptr)
{
    QByteArray sceneTail;
    if (cache && !cache->records.isEmpty()) {
        records = cache->records;
        sceneTail = cache->sceneTail;
    } else {
        // The largest in the local catalog is 4.3 MiB.
        const auto sceneData = archiveMember(zip, "scene.scn", 16 * 1024 * 1024);
        if (sceneData.isEmpty()) {
            error = QStringLiteral("Expected a scene.scn file up to 16 MiB.");
            return false;
        }
        const QJsonObject tree = decodeSceneRecords(sceneData, error);
        records = tree.value("records").toArray();
        if (records.isEmpty())
            return false;
        sceneTail = sceneData.mid(tree.value("recordEnd").toInteger());
        if (cache) {
            cache->records = records;
            cache->sceneTail = sceneTail;
        }
    }
    // Copies come first: what scripts then set on them is applied as on any stored object.
    QSet<QString> grafted;
    if (!writes.grafts.isEmpty())
        records = withGrafts(records, sceneTail, writes, grafted);
    if (!enabled.isEmpty() || !cameraMasks.isEmpty()) {
        for (qsizetype i = 0; i < records.size(); ++i) {
            auto node = records.at(i).toObject();
            if (node.value("name") == "sceneobjects") {
                node.insert("children", withEnabledStates(node.value("children").toArray(), enabled, cameraMasks));
                records.replace(i, node);
            }
        }
    }
    static const bool showHints = qEnvironmentVariableIntValue("SNAPCAM_SHOW_HINTS");
    if (!showHints) {
        for (qsizetype i = 0; i < records.size(); ++i) {
            auto node = records.at(i).toObject();
            if (node.value("name") == "sceneobjects") {
                node.insert("children", withoutHints(node.value("children").toArray(), nullptr));
                records.replace(i, node);
            }
        }
    }
    if (!writes.made.isEmpty() || !writes.fields.isEmpty() || !writes.parents.isEmpty()) {
        for (qsizetype i = 0; i < records.size(); ++i) {
            auto node = records.at(i).toObject();
            if (node.value("name") == "sceneobjects") {
                QJsonArray objects = withSceneEdits(node.value("children").toArray(), writes, true, grafted);
                if (!writes.parents.isEmpty())
                    objects = withParents(objects, writes.parents);
                node.insert("children", objects);
                records.replace(i, node);
            }
            // Textures scripts made (a render target of their own, for one) join the scene's assets.
            if (node.value("name") == "assets") {
                QJsonArray assets = node.value("children").toArray();
                for (const auto &made : writes.made) {
                    if (made.type != "Asset.Texture")
                        continue;
                    QJsonArray fields{QJsonObject{{"name", "uid"}, {"value", made.uid}}, QJsonObject{{"name", "type"}, {"value", made.type}},
                                      QJsonObject{{"name", "name"}, {"value", made.name}}};
                    const QJsonObject set = writes.fields.value(made.uid);
                    for (auto it = set.constBegin(); it != set.constEnd(); ++it) {
                        QJsonObject field = it.value().toObject();
                        field.insert("name", it.key());
                        fields.append(field);
                    }
                    assets.append(QJsonObject{{"name", ""}, {"children", fields}});
                }
                node.insert("children", assets);
                records.replace(i, node);
            }
        }
    }
    if (!writes.isEmpty()) {
        for (qsizetype i = 0; i < records.size(); ++i) {
            auto node = records.at(i).toObject();
            if (node.value("name") == "sceneobjects" && (!writes.componentMaterials.isEmpty() || !writes.componentStretch.isEmpty())) {
                node.insert("children", withComponentMaterials(node.value("children").toArray(), writes.componentMaterials,
                                                               writes.componentStretch));
                records.replace(i, node);
            } else if (node.value("name") == "assets" && (!writes.materialTextures.isEmpty() || !writes.materialClones.isEmpty())) {
                node.insert("children", withMaterialTextures(node.value("children").toArray(), writes.materialTextures, writes.materialClones));
                records.replace(i, node);
            }
        }
    }
    Assets assets;
    assets.time = time;
    assets.cache = cache;
    assets.hairGravity = writes.hairGravity;
    for (auto it = writes.scriptMeshes.constBegin(); it != writes.scriptMeshes.constEnd(); ++it)
        if (const auto built = scriptMesh(it.value()))
            assets.scriptMeshes.insert(it.key(), built);
    for (const auto &entry : group(records, "assets")) {
        const auto asset = entry.toObject().value("children").toArray();
        const QString uid = value(asset, "uid");
        if (uid.isEmpty())
            continue;
        if (assets.byUid.contains(uid)) {
            error = QStringLiteral("Duplicate asset UID %1.").arg(uid);
            return false;
        }
        assets.byUid.insert(uid, asset);
    }
    collect(zip, assets, group(records, "sceneobjects"), effects);
    if (faces)
        collectFaces(zip, assets, group(records, "sceneobjects"), *faces);
    if (eyeColors)
        collectEyeColors(zip, assets, group(records, "sceneobjects"), *eyeColors);
    if (images)
        collectImages(zip, assets, group(records, "sceneobjects"), QRectF(QPointF(-1, -1), QPointF(1, 1)), true, true,
                      *images);
    if (meshes && lights && cameras && rig) {
        QString rigError;
        readLensRig(records, sceneTail, *rig, rigError);
        collectSplines(group(records, "sceneobjects"), sceneTail, QMatrix4x4(), assets);
        collectMeshes(zip, assets, group(records, "sceneobjects"), {}, *meshes, *lights, *cameras, *rig, heads);
    }
    if (animated)
        *animated = assets.animated;
    return true;
}
} // namespace

QList<int> lensAnimationState(const LensResolveCache &cache, double time)
{
    QList<int> state;
    for (auto it = cache.animatedProviders.cbegin(); it != cache.animatedProviders.cend(); ++it)
        state.append(animatedFrame(it.value(), time));
    for (auto it = cache.videoFrameByUid.cbegin(); it != cache.videoFrameByUid.cend(); ++it)
        state.append(it.value());
    return state;
}

bool resolvePostEffects(const QByteArray &zip, QList<LensPostEffect> &effects, QString &error, double time)
{
    QJsonArray records;
    if (!readScene(zip, records, effects, error, nullptr, time))
        return false;
    std::stable_sort(effects.begin(), effects.end(),
                     [](const LensPostEffect &a, const LensPostEffect &b) { return a.renderOrder < b.renderOrder; });
    return true;
}

bool resolveLensDraws(const QByteArray &zip, LensDrawList &draws, QString &error, double time,
                      const QHash<QString, bool> &enabled, const QHash<QString, QString> &cameraMasks,
                      LensResolveCache *cache, const LensSceneWrites &writes)
{
    draws = {};
    QJsonArray records;
    QList<LensPostEffect> effects;
    QList<LensFaceEffect> faces;
    QList<LensImageEffect> images;
    QList<LensMeshEffect> meshes;
    if (!readScene(zip, records, effects, error, &faces, time, &images, enabled, cameraMasks, &draws.animated, cache, &meshes,
                   &draws.lights, &draws.cameras, &draws.rig, &draws.eyeColorEffects, writes, &draws.heads) ||
        !buildRenderPlan(records, draws.plan, error))
        return false;
    // Models scripts built.
    {
        QHash<QString, QJsonArray> assetsByUid;
        for (const auto &asset : group(records, "assets")) {
            const auto fields = asset.toObject().value("children").toArray();
            assetsByUid.insert(value(fields, "uid"), fields);
        }
        const std::function<void(const QJsonArray &, bool)> look = [&](const QJsonArray &objects, bool shown) {
            for (const auto &entry : objects) {
                const auto object = entry.toObject().value("children").toArray();
                const QString objectUid = value(object, "uid");
                const bool objectOn = shown && enabled.value(objectUid, field(object, "isuserenabled").value("value").toBool(true));
                for (const auto &componentEntry : group(object, "components")) {
                    const auto component = componentEntry.toObject().value("children").toArray();
                    const QJsonObject built = field(component, "scriptBuild").value("value").toObject();
                    const QString uid = value(component, "uid");
                    if (value(component, "type") != "Component.MLComponent" || built.isEmpty() || !objectOn ||
                        !enabled.value(uid, field(component, "isenabled").value("value").toBool(true)))
                        continue;
                    LensDrawList::Model model;
                    model.component = uid;
                    model.file = filePath(group(assetsByUid.value(built.value("model").toString()), "provider"));
                    for (const auto &inputEntry : built.value("inputs").toArray()) {
                        const QJsonObject given = inputEntry.toObject();
                        LensDrawList::Model::Input input;
                        input.name = given.value("name").toString();
                        const auto provider = group(assetsByUid.value(given.value("texture").toString()), "provider");
                        if (value(provider, "type") == "Provider.FaceCropTextureProvider") {
                            input.crop = true;
                            input.face = field(provider, "faceIndex").value("value").toInt(0);
                            input.scale = field(provider, "textureScale").value("value").toArray().at(0).toDouble(1.25);
                            input.mouthWeight = field(provider, "ahqFCMW").value("value").toDouble(0.1);
                        }
                        model.inputs.append(input);
                    }
                    for (const auto &outputEntry : built.value("outputs").toArray()) {
                        const QJsonObject given = outputEntry.toObject();
                        const QString name = given.value("name").toString();
                        model.outputs.append({name, given.value("texture").toString().isEmpty() ? QString()
                                                                                              : QStringLiteral("supplied:model %1 %2").arg(uid, name)});
                    }
                    if (!model.file.isEmpty())
                        draws.models.append(model);
                }
                look(group(object, "children"), objectOn);
            }
        };
        look(group(records, "sceneobjects"), true);
    }
    QString hairModelUid;
    for (const auto &asset : group(records, "assets")) {
        const auto fields = asset.toObject().value("children").toArray();
        const auto provider = group(fields, "provider");
        if (value(fields, "type") == "Asset.MLAsset" && value(fields, "name").contains("bald", Qt::CaseInsensitive)) {
            draws.hidesHair = true;
            draws.hairModelFile = value(provider, "filename").toUtf8();
            hairModelUid = value(fields, "uid");
        }
        if (value(fields, "type") == "Asset.Material" && value(fields, "name").contains("ML Bald", Qt::CaseInsensitive)) {
            for (const auto &pass : group(fields, "passes"))
                for (const auto &property : group(pass.toObject().value("children").toArray(), "properties")) {
                    const auto entry = property.toObject().value("children").toArray();
                    const auto number = field(entry, "value").value("value");
                    if (!number.isDouble())
                        continue;
                    if (value(entry, "name") == "edgecrop")
                        draws.baldEdgeCrop = number.toDouble();
                    else if (value(entry, "name") == "edgeBlur")
                        draws.baldEdgeBlur = number.toDouble();
                }
        }
        if (value(provider, "type") == "Provider.FaceCropTextureProvider") {
            // "ahqFCMW" is the name the scene stores for the weight between the eyes and the mouth.
            draws.faceCropScale = field(provider, "textureScale").value("value").toArray().at(0).toDouble(1.25);
            draws.faceCropMouthWeight = field(provider, "ahqFCMW").value("value").toDouble(0.1);
        }
        if (value(provider, "type") == "Provider.FaceTextureProvider") {
            LensDrawList::FaceTexture cut;
            cut.key = QStringLiteral("face texture ") + value(fields, "uid");
            cut.faceIndex = field(provider, "faceIndex").value("value").toInt(0);
            cut.region = field(provider, "faceRegion").value("value").toInt(0);
            const auto scale = field(provider, "scale").value("value").toArray(), offset = field(provider, "offset").value("value").toArray();
            cut.scaleX = scale.at(0).toDouble(1), cut.scaleY = scale.at(1).toDouble(1);
            cut.offsetX = offset.at(0).toDouble(0), cut.offsetY = offset.at(1).toDouble(0);
            draws.faceTextures.append(cut);
        }
        if (value(provider, "type") == "Provider.SegmentationTextureProvider" && !draws.segmentationKinds.contains(value(provider, "selectedMask")))
            draws.segmentationKinds.append(value(provider, "selectedMask"));
    }
    // The "Bald Character" component: a script given the model and a `mode`, which builds the model
    // component itself and feeds the model's second input by the mode (its Script0.js: hair, brows,
    // beard, bald are the four places of a one-in-four list; anything else is bald).
    if (draws.hidesHair) {
        const std::function<void(const QJsonArray &)> look = [&](const QJsonArray &objects) {
            for (const auto &entry : objects) {
                const auto object = entry.toObject().value("children").toArray();
                for (const auto &componentEntry : group(object, "components")) {
                    const auto component = componentEntry.toObject().value("children").toArray();
                    if (value(component, "type") != "Component.ScriptComponent")
                        continue;
                    QString modelUid, modeUid;
                    for (const auto &inputEntry : group(component, "scriptObjects")) {
                        const auto input = inputEntry.toObject().value("children").toArray();
                        if (value(input, "name") == "model")
                            modelUid = value(group(input, "scriptObject"), "uid");
                        else if (value(input, "name") == "mode")
                            modeUid = value(group(input, "scriptObject"), "uid");
                    }
                    if (modelUid.isEmpty() || modelUid != hairModelUid)
                        continue;
                    QString mode;
                    for (const auto &valueEntry : group(group(component, "valuesManager"), "values")) {
                        const auto stored = valueEntry.toObject().value("children").toArray();
                        if (value(stored, "uid") == modeUid)
                            mode = value(stored, "value");
                    }
                    const int place = mode == "hair" ? 0 : mode == "brows" ? 1 : mode == "beard" ? 2 : 3;
                    draws.hairModelByComponent = true;
                    draws.hairModelCondition = {0, 0, 0, 0};
                    draws.hairModelCondition[place] = 1;
                }
                look(group(object, "children"));
            }
        };
        look(group(records, "sceneobjects"));
    }
    // A Lens that turns its model component off (the hair template does on a slow device, or
    // when it draws under ten frames a second) shows the wearer's own hair: nothing is hidden.
    if (draws.hidesHair) {
        bool any = false, on = false;
        const std::function<void(const QJsonArray &)> look = [&](const QJsonArray &objects) {
            for (const auto &entry : objects) {
                const auto object = entry.toObject().value("children").toArray();
                const bool objectOn = field(object, "isuserenabled").value("value").toBool(true);
                for (const auto &componentEntry : group(object, "components")) {
                    const auto component = componentEntry.toObject().value("children").toArray();
                    if (value(component, "type") != "Component.MLComponent")
                        continue;
                    any = true;
                    on = on || (objectOn && field(component, "isenabled").value("value").toBool(true));
                }
                // Children of an object that is off are off with it; they still count as present.
                if (objectOn)
                    look(group(object, "children"));
                else {
                    const bool before = on;
                    look(group(object, "children"));
                    on = before;
                }
            }
        };
        look(group(records, "sceneobjects"));
        if (any && !on) {
            draws.hidesHair = false;
            draws.hairModelOff = true;
        }
    }
    for (const auto &effect : std::as_const(faces))
        draws.faceEffects[effect.component].append(effect);
    for (const auto &effect : std::as_const(effects))
        draws.postEffects[effect.component].append(effect);
    for (const auto &effect : std::as_const(images))
        draws.imageEffects[effect.component].append(effect);
    for (const auto &effect : std::as_const(meshes))
        draws.meshEffects[effect.component].append(effect);
    collectStretches(group(records, "sceneobjects"), draws.stretchEffects);
    collectInsets(group(records, "sceneobjects"), draws.insetEffects);
    {
        QHash<QString, QString> assetTypes;
        for (const auto &entry : group(records, "assets")) {
            const auto asset = entry.toObject().value("children").toArray();
            assetTypes.insert(value(asset, "uid"), value(asset, "type"));
        }
        collectBodyTracked(group(records, "sceneobjects"), assetTypes, false, draws.underBodyTracking);
    }
    draws.liquify = readFaceWarps(records).liquify;
    for (const auto &step : std::as_const(draws.plan.cameras))
        for (const auto &visual : step.visuals)
            draws.liquifyComponents += visual.type == "Component.LiquifyVisual";
    return true;
}

GpuMesh imageMesh(const LensImageEffect &effect, QSize frame)
{
    GpuMesh mesh;
    QRectF r = effect.rect;
    // Mode 5: the rectangle stays, and shows the middle of the texture in the texture's own shape.
    double cutU = 0, cutV = 0;
    if (effect.textureStretch == 5 && !frame.isEmpty() && !r.isEmpty()) {
        const QSize size = effect.textureSize.isEmpty() ? frame : effect.textureSize;
        const double box = r.width() * frame.width() / (r.height() * frame.height());
        const double shape = double(size.width()) / size.height();
        if (box > shape)
            cutV = (1 - shape / box) / 2;
        else
            cutU = (1 - box / shape) / 2;
    } else
    if (effect.textureStretch != 2 && !effect.textureSize.isEmpty() && !frame.isEmpty() && !r.isEmpty()) {
        // Keep the texture's shape, about the rectangle's center. Mode 1 covers the
        // rectangle and overflows it: checked against the original client with a
        // 1080x1920 vignette on a 16:9 frame (Lens 53429930876; fitting inside or
        // stretching were both clearly worse). Mode 0 is taken to fit inside; no
        // reference has exercised it.
        const double width = r.width() * frame.width(), height = r.height() * frame.height();
        const double shape = double(effect.textureSize.width()) / effect.textureSize.height();
        double w, h;
        if (effect.textureStretch == 3) {
            // FitHeight: the rectangle's height, the width from the picture's shape.
            h = r.height();
            w = h * frame.height() * shape / frame.width();
        } else if (effect.textureStretch == 4) {
            // FitWidth: the rectangle's width, the height from the picture's shape.
            w = r.width();
            h = w * frame.width() / shape / frame.height();
        } else {
            const bool widthLimits = (width / height < shape) == (effect.textureStretch == 0);
            w = widthLimits ? r.width() : r.height() * frame.height() * shape / frame.width();
            h = widthLimits ? r.width() * frame.width() / shape / frame.height() : r.height();
        }
        r = QRectF(r.center().x() - w / 2, r.center().y() - h / 2, w, h);
    }
    const float u0 = float(effect.flipX ? 1 - cutU : cutU), u1 = 1 - u0, v0 = float(effect.flipY ? 1 - cutV : cutV), v1 = 1 - v0;
    const QPointF corners[4] = {r.topLeft(), r.topRight(), r.bottomLeft(), r.bottomRight()};
    const double c = std::cos(effect.rotation), s = std::sin(effect.rotation);
    for (const QPointF &corner : corners) {
        if (effect.rotation == 0 || frame.isEmpty()) {
            mesh.positions << float(corner.x()) << float(corner.y());
            continue;
        }
        // Turned in pixels, so that the rectangle keeps its shape on a picture that is not square.
        const double x = (corner.x() - r.center().x()) * frame.width(), y = (corner.y() - r.center().y()) * frame.height();
        mesh.positions << float(r.center().x() + (c * x - s * y) / frame.width()) << float(r.center().y() + (s * x + c * y) / frame.height());
    }
    mesh.texture0 << u0 << v0 << u1 << v0 << u0 << v1 << u1 << v1;
    mesh.texture1 = mesh.texture0;
    mesh.indices << 0 << 1 << 2 << 2 << 1 << 3;
    return mesh;
}

GpuMesh faceMesh(const LensFaceEffect &effect, const QList<FacePoints> &faces, const QList<Triangle> &triangles,
                 QSize frame)
{
    GpuMesh mesh;
    if (effect.faceIndex < 0 || effect.faceIndex >= faces.size() || effect.originalFaceIndex >= faces.size() ||
        frame.isEmpty())
        return mesh;
    const FacePoints &points = faces[effect.faceIndex];
    for (int i = 0; i < int(points.size()); ++i) {
        // Image pixels (y down) to clip coordinates (y up).
        mesh.positions << float(2 * points[i].x() / frame.width() - 1) << float(1 - 2 * points[i].y() / frame.height());
        // Stored coordinates and images both count v from the top row. Textures
        // are uploaded bottom row first, so v is flipped here.
        QPointF uv = effect.texCoords[i];
        if (effect.originalFaceIndex >= 0) {
            const QPointF source = faces[effect.originalFaceIndex][i];
            uv = QPointF(source.x() / frame.width(), source.y() / frame.height());
        }
        mesh.texture0 << float(uv.x()) << float(1 - uv.y());
        mesh.texture1 << float(effect.maskCoords[i].x()) << float(1 - effect.maskCoords[i].y());
    }
    for (const auto &triangle : triangles)
        for (int index : triangle)
            mesh.indices << quint16(index);
    return mesh;
}
