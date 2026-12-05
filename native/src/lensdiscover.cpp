#include "lensdiscover.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>

namespace {

// The desktop client's own identification, as the archive expects it.
const char *const agent = "SnapCamera/1.21.0.0 (Windows 11 Version 2009)";
constexpr qint64 answerCap = 8 << 20;

QNetworkRequest requestFor(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", agent);
    request.setRawHeader("X-Installation-Id", "default");
    request.setRawHeader("Origin", "https://localhost/");
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(20000);
    return request;
}

QString stringOf(const QJsonObject &object, const char *key)
{
    return object.value(QLatin1String(key)).toString().trimmed();
}

// The archive marks names from its own database with a leading star; the
// browser shows the plain name.
QString lensName(const QJsonObject &object, const QString &fallback)
{
    QString name = stringOf(object, "lens_name");
    while (name.startsWith('*'))
        name.remove(0, 1);
    return name.isEmpty() ? fallback : name;
}

QString firstUrl(const QJsonObject &object, std::initializer_list<const char *> keys, bool video = false)
{
    for (const char *key : keys) {
        const QString url = stringOf(object, key);
        if (url.isEmpty())
            continue;
        const bool isVideo = url.endsWith(".mp4", Qt::CaseInsensitive);
        if (video == isVideo)
            return url;
    }
    return {};
}

QVariantList lensesOf(const QByteArray &json)
{
    QVariantList out;
    const auto document = QJsonDocument::fromJson(json);
    const auto lenses = document.object().value("lenses").toArray();
    out.reserve(lenses.size());
    for (const QJsonValue &value : lenses) {
        const auto lens = value.toObject();
        const auto id = lens.value("unlockable_id").toVariant().toString();
        if (id.isEmpty())
            continue;
        const auto name = lensName(lens, id);
        // A still to show in the grid, then a larger one, then the snapcode; a
        // clip for the preview when the archive has one.
        QString poster = firstUrl(lens, {"thumbnail_media_poster_url", "standard_media_poster_url",
                                         "standard_media_url", "thumbnail_media_url"});
        const QString video = firstUrl(lens, {"standard_media_url"}, true);
        if (poster.isEmpty())
            poster = stringOf(lens, "icon_url");
        if (poster.isEmpty())
            poster = stringOf(lens, "snapcode_url");
        out.append(QVariantMap{
            {"id", id},
            {"name", name},
            {"creator", stringOf(lens, "user_display_name")},
            {"icon", stringOf(lens, "icon_url")},
            {"poster", poster},
            {"video", video},
            {"snapcode", stringOf(lens, "snapcode_url")},
            {"deeplink", stringOf(lens, "deeplink")},
            {"status", stringOf(lens, "lens_status")},
        });
    }
    return out;
}

QVariantList shelvesOf(const QByteArray &json)
{
    QVariantList out;
    const auto items = QJsonDocument::fromJson(json).object().value("items").toArray();
    out.reserve(items.size());
    for (const QJsonValue &value : items) {
        const auto item = value.toObject();
        const auto id = stringOf(item, "id");
        if (id.isEmpty())
            continue;
        out.append(QVariantMap{
            {"id", id},
            {"title", stringOf(item, "title")},
            {"description", stringOf(item, "description")},
            {"count", item.value("lens_count").toInt()},
            {"poster", item.value("thumbnails").toObject().value("primary").toString()},
        });
    }
    return out;
}

} // namespace

LensDiscover::LensDiscover(QObject *parent) : QObject(parent)
{
    clock.start();
    idle.setSingleShot(true);
    connect(&idle, &QTimer::timeout, this, &LensDiscover::send);
}

void LensDiscover::useArchive(const QUrl &base, int pauseMs)
{
    baseUrl = base;
    this->pauseMs = pauseMs;
}

void LensDiscover::loadCategories()
{
    Wanted what;
    what.kind = Kind::Categories;
    what.url = QUrl(baseUrl.toString() + QStringLiteral("/explorer/categories"));
    what.label = tr("Shelves");
    ask(what);
}

void LensDiscover::top()
{
    Wanted what;
    what.kind = Kind::Top;
    what.url = QUrl(baseUrl.toString() + QStringLiteral("/explorer/top"));
    what.label = tr("Popular Lenses");
    what.shelf = QString();
    if (!currentShelf.isEmpty()) {
        currentShelf.clear();
        emit shelfChanged();
    }
    ask(what);
}

void LensDiscover::search(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        clear();
        return;
    }
    Wanted what;
    what.kind = Kind::Search;
    what.url = QUrl(baseUrl.toString() + QStringLiteral("/explorer/search"));
    what.body = QJsonDocument(QJsonObject{{"query", trimmed}}).toJson(QJsonDocument::Compact);
    what.label = trimmed;
    what.shelf = QString();
    wanted = trimmed;
    emit queryChanged();
    ask(what);
}

void LensDiscover::category(const QString &id)
{
    const QString trimmed = id.trimmed();
    if (trimmed.isEmpty())
        return;
    QUrl url(baseUrl.toString() + QStringLiteral("/explorer/category/lenses"));
    QUrlQuery query;
    query.addQueryItem("category", trimmed);
    query.addQueryItem("limit", "32");
    query.addQueryItem("offset", "0");
    url.setQuery(query);
    Wanted what;
    what.kind = Kind::Category;
    what.url = url;
    what.label = trimmed;
    what.shelf = trimmed;
    currentShelf = trimmed;
    emit shelfChanged();
    ask(what);
}

void LensDiscover::clear()
{
    ++epoch;
    queue.clear();
    idle.stop();
    found.clear();
    wanted.clear();
    currentShelf.clear();
    say(QString());
    emit resultsChanged();
    emit queryChanged();
    emit shelfChanged();
    emit busyChanged();
}

void LensDiscover::say(const QString &text)
{
    if (message == text)
        return;
    message = text;
    emit statusChanged();
}

void LensDiscover::ask(const Wanted &what)
{
    // The newest page (search, shelf or popular) replaces one still waiting, but
    // the shelves are a page of their own and keep their place.
    for (qsizetype i = queue.size() - 1; i >= 0; --i) {
        const bool shelves = queue.at(i).kind == Kind::Categories;
        if ((what.kind == Kind::Categories) == shelves)
            queue.removeAt(i);
    }
    Wanted wanted = what;
    wanted.epoch = ++epoch;
    queue.append(wanted);
    emit busyChanged();
    if (!pending)
        send();
}

void LensDiscover::send()
{
    if (pending || queue.isEmpty())
        return;
    const qint64 wait = pauseMs - clock.elapsed();
    if (wait > 0) {
        idle.start(int(wait));
        return;
    }
    idle.stop();
    const Wanted what = queue.takeFirst();
    QNetworkRequest request = requestFor(what.url);
    if (!what.body.isEmpty())
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    pending = what.body.isEmpty() ? network.get(request) : network.post(request, what.body);
    connect(pending, &QNetworkReply::finished, this, [this, what] {
        QNetworkReply *reply = pending;
        if (!reply)
            return;
        pending = nullptr;
        clock.restart();
        const QByteArray bytes = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto error = reply->error();
        reply->deleteLater();
        if (what.kind != Kind::Categories && what.epoch != epoch) {
            // A newer search or shelf replaced this one; its answer is dropped.
        } else if (error != QNetworkReply::NoError || status < 200 || status >= 300) {
            found.clear();
            say(tr("Could not reach the Lens archive. Check the connection and try again."));
            emit resultsChanged();
        } else if (bytes.size() > answerCap) {
            say(tr("The Lens archive's answer was too large."));
        } else {
            take(bytes, what);
        }
        emit busyChanged();
        if (!queue.isEmpty())
            send();
    });
}

void LensDiscover::take(const QByteArray &json, const Wanted &what)
{
    if (what.kind == Kind::Categories) {
        const auto shelves = shelvesOf(json);
        if (!shelves.isEmpty()) {
            this->shelves = shelves;
            emit categoriesChanged();
        }
        return;
    }
    const auto lenses = lensesOf(json);
    found = lenses;
    emit resultsChanged();
    if (lenses.isEmpty())
        say(tr("Nothing found for “%1”.").arg(what.label));
    else
        say(tr("%n Lens(es)", "", int(lenses.size())));
}
