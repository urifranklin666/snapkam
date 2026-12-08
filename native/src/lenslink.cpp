#include "lenslink.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>

namespace {
QByteArray get(QNetworkAccessManager &network, QNetworkRequest request, qsizetype limit)
{
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto *reply = network.get(request);
    reply->setReadBufferSize(65536);
    QEventLoop wait;
    QTimer deadline;
    QByteArray bytes;
    auto read = [&] {
        bytes += reply->read(limit + 1 - bytes.size());
        if (bytes.size() > limit)
            reply->abort();
    };
    QObject::connect(reply, &QNetworkReply::readyRead, &wait, read);
    QObject::connect(reply, &QNetworkReply::finished, &wait, &QEventLoop::quit);
    QObject::connect(&deadline, &QTimer::timeout, reply, &QNetworkReply::abort);
    deadline.setSingleShot(true);
    deadline.start(15000);
    if (!reply->isFinished())
        wait.exec();
    if (bytes.size() <= limit && reply->bytesAvailable())
        read();
    if (reply->error() != QNetworkReply::NoError || bytes.size() > limit ||
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
        bytes.clear();
    delete reply;
    return bytes;
}

QJsonObject lensInfo(const QByteArray &html)
{
    static const QRegularExpression nextData(
        QStringLiteral(R"re(<script\b[^>]*\bid="__NEXT_DATA__"[^>]*>(.*?)</script>)re"),
        QRegularExpression::DotMatchesEverythingOption);
    const auto match = nextData.match(QString::fromUtf8(html));
    return QJsonDocument::fromJson(match.captured(1).toUtf8()).object().value("props").toObject()
        .value("pageProps").toObject().value("lensDisplayInfo").toObject();
}

QJsonObject archivedLensResource(QNetworkAccessManager &network, const QString &uuid, const QString &id)
{
    const auto original = QStringLiteral("https://lens.snapchat.com/") + uuid;
    const auto availability = QUrl::fromEncoded(
        QByteArrayLiteral("https://archive.org/wayback/available?url=") + QUrl::toPercentEncoding(original));
    const auto response = QJsonDocument::fromJson(get(network, QNetworkRequest(availability), 64 * 1024));
    const auto closest = response.object().value("archived_snapshots").toObject().value("closest").toObject();
    const auto timestamp = closest.value("timestamp").toString();
    static const QRegularExpression format(QStringLiteral("\\A[0-9]{14}\\z"));
    if (!closest.value("available").toBool() || !format.match(timestamp).hasMatch())
        return {};
    const QUrl replay(QStringLiteral("https://web.archive.org/web/") + timestamp + "id_/" + original);
    const auto snapshot = lensInfo(get(network, QNetworkRequest(replay), 2 * 1024 * 1024));
    // Older pages name the Lens only by its code (the UUID), with no numeric ID: the code has
    // to match, and the ID where the page gives one. The package's checksum is checked on download.
    const QString snapshotId = snapshot.value("lensId").toString();
    if ((!snapshotId.isEmpty() && snapshotId != id) ||
        snapshot.value("scannableUuid").toString().compare(uuid, Qt::CaseInsensitive) != 0)
        return {};
    return snapshot.value("lensResource").toObject();
}
}

QUrl snapchatLensPage(const QUrl &shareLink)
{
    const auto host = shareLink.host();
    if (shareLink.scheme() != "https" || !shareLink.userInfo().isEmpty() || shareLink.port(443) != 443 ||
        (host != "snapchat.com" && host != "www.snapchat.com" && host != "lens.snapchat.com"))
        return {};
    const auto path = shareLink.path();
    QString uuid;
    if (path.startsWith("/lens/"))
        uuid = path.mid(6);
    else if (path == "/unlock" || path == "/unlock/")
        uuid = QUrlQuery(shareLink).queryItemValue("uuid");
    else if (host == "lens.snapchat.com")
        uuid = path.mid(1);
    if (uuid.endsWith('/'))
        uuid.chop(1);
    static const QRegularExpression format(QStringLiteral("\\A[0-9a-fA-F]{32}\\z"));
    if (!format.match(uuid).hasMatch())
        return {};
    return QUrl(QStringLiteral("https://www.snapchat.com/lens/") + uuid.toLower());
}

namespace {
// The signed package for a Lens id, from Jaku's unlock endpoint. `info` is the
// Snapchat page's lensDisplayInfo when the id came from a share link (its
// lensResource is the fallback for an archive that keeps an older package);
// `creator` and `deeplink` go into the catalog entry. A Discover listing has
// neither a page nor a `info`.
QByteArray downloadPackage(QNetworkAccessManager &network, const QString &id, const QJsonObject &info,
                           const QString &name, const QString &creator, const QString &deeplink, const QUrl &page,
                           QString &error, QJsonObject *catalogEntry, QJsonObject *unlockRecord)
{
    QUrl unlock(QStringLiteral("https://snapchatreverse.jaku.tv/vc/v1/explorer/unlock"));
    QUrlQuery query;
    query.addQueryItem("uid", id);
    unlock.setQuery(query);
    QNetworkRequest request(unlock);
    request.setRawHeader("User-Agent", "SnapCamera/1.21.0.0 (Windows 11 Version 2009)");
    request.setRawHeader("X-Installation-Id", "default");
    request.setRawHeader("Origin", "https://localhost/");
    auto metadata = QJsonDocument::fromJson(get(network, request, 64 * 1024)).object();
    const auto archiveId = metadata.value("lens_id");
    const auto resolvedId = archiveId.isString() ? archiveId.toString() : QString::number(archiveId.toInteger());
    QUrl archive(metadata.value("lens_url").toString());
    const auto safeHttps = [](const QUrl &url) {
        return url.isValid() && url.scheme() == "https" && url.userInfo().isEmpty() && url.port(443) == 443;
    };
    QByteArray checksum;
    if (resolvedId != id || !safeHttps(archive) || archive.host() != "snap-storage.jaku.tv") {
        // The Wine catalog can preserve an original signed package from a public page
        // snapshot. The native renderer still expects a ZIP compatible with its loader.
        if (unlockRecord) {
            auto resource = info.value("lensResource").toObject();
            if (resource.isEmpty() && !page.isEmpty())
                resource = archivedLensResource(network, page.path().section('/', -1), id);
            const QUrl candidate(resource.value("archiveLink").toString());
            const auto signature = resource.value("signature").toString();
            const auto hash = resource.value("checkSum").toString();
            static const QRegularExpression sha256(QStringLiteral("\\A[0-9A-Fa-f]{64}\\z"));
            if (safeHttps(candidate) && (candidate.host() == "bolt-gcdn.sc-cdn.net" ||
                candidate.host() == "lens-storage.storage.googleapis.com") &&
                !signature.isEmpty() && sha256.match(hash).hasMatch()) {
                archive = candidate;
                checksum = hash.toLatin1().toLower();
                metadata = {{"lens_id", id.toLongLong()}, {"signature", signature}, {"sha256", hash}};
            }
        }
        if (checksum.isEmpty()) {
            error = QCoreApplication::translate("LensLink", "Found %1, but no signed package was available in the archives checked.").arg(name);
            return {};
        }
    }
    const auto data = get(network, QNetworkRequest(archive), 16 * 1024 * 1024);
    const bool zip = data.startsWith("PK\x03\x04");
    // The archive serves ZIPs today, but the engine reads the older LZC packages too,
    // so a signed URL that returns one is as usable as a ZIP (its checksum, when the
    // fallback gave one, is still checked below).
    const bool lzc = data.startsWith(QByteArrayView("LZC\0", 4));
    if ((!zip && !lzc) || (!checksum.isEmpty() &&
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != checksum)) {
        error = QCoreApplication::translate("LensLink", "Could not download a valid archive for %1.").arg(name);
        return {};
    }
    if (catalogEntry) {
        *catalogEntry = {
            {"unlockable_id", id}, {"lens_name", name}, {"lens_status", "Live"},
            {"user_display_name", creator}, {"deeplink", deeplink},
        };
    }
    if (unlockRecord)
        *unlockRecord = metadata;
    return data;
}
} // namespace

QByteArray downloadLensArchive(const QUrl &page, QString &name, QString &error,
    QJsonObject *catalogEntry, QJsonObject *unlockRecord)
{
    QNetworkAccessManager network;
    const auto info = lensInfo(get(network, QNetworkRequest(page), 2 * 1024 * 1024));
    const auto id = info.value("lensId").toString();
    static const QRegularExpression digits(QStringLiteral("\\A[0-9]{1,20}\\z"));
    if (!digits.match(id).hasMatch() || info.value("scannableUuid").toString().compare(
            page.path().section('/', -1), Qt::CaseInsensitive) != 0) {
        error = QCoreApplication::translate("LensLink", "Could not identify the Lens on Snapchat.");
        return {};
    }
    name = info.value("lensName").toString();
    if (name.isEmpty())
        name = id;
    return downloadPackage(network, id, info, name, info.value("lensCreatorDisplayName").toString(),
                           info.value("unlockUrl").toString(), page, error, catalogEntry, unlockRecord);
}

QByteArray downloadJakuLens(const QString &id, const QString &name, const QString &creator, const QString &deeplink,
    QString &error, QJsonObject *catalogEntry, QJsonObject *unlockRecord)
{
    QNetworkAccessManager network;
    return downloadPackage(network, id, QJsonObject(), name, creator, deeplink, QUrl(), error, catalogEntry, unlockRecord);
}
