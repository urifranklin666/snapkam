#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantList>

class QNetworkReply;

// Jaku's Lens archive, for the Discover page: its search, its shelves of
// categories and the Lenses in them. Each Lens is a map for QML:
//   id, name, creator, icon, poster, video, snapcode, deeplink, status.
// `poster` and `icon` are picture URLs (Qt Quick loads them); `video` is the
// preview clip when the archive has one. The server is the preservation one
// the Lens import already uses; requests go one at a time, at least
// `pauseMs` apart, and only the newest search or shelf is kept.
class LensDiscover : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList results READ results NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList categories READ categories NOTIFY categoriesChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString query READ query NOTIFY queryChanged)
    Q_PROPERTY(QString shelf READ shelf NOTIFY shelfChanged)

public:
    explicit LensDiscover(QObject *parent = nullptr);

    QVariantList results() const { return found; }
    QVariantList categories() const { return shelves; }
    bool busy() const { return pending != nullptr || !queue.isEmpty(); }
    QString status() const { return message; }
    QString query() const { return wanted; }
    QString shelf() const { return currentShelf; }

    // The shelves Jaku offers, the most popular Lenses, a search's results, and
    // one shelf's Lenses. A new call replaces what was asked for but not yet sent.
    Q_INVOKABLE void loadCategories();
    Q_INVOKABLE void top();
    Q_INVOKABLE void search(const QString &text);
    Q_INVOKABLE void category(const QString &id);
    Q_INVOKABLE void clear();
    // Where the archive is, and how long to leave between requests: for tests
    // and for a mirror. The default is Jaku's server, three seconds apart.
    void useArchive(const QUrl &base, int pauseMs = 3000);

signals:
    void resultsChanged();
    void categoriesChanged();
    void busyChanged();
    void statusChanged();
    void queryChanged();
    void shelfChanged();

private:
    enum class Kind { Categories, Top, Search, Category };
    struct Wanted {
        Kind kind = Kind::Top;
        QUrl url;
        QByteArray body;
        QString label;
        QString shelf;
        quint64 epoch = 0;
    };
    void ask(const Wanted &what);
    void send();
    void take(const QByteArray &json, const Wanted &what);
    void say(const QString &text);

    QUrl baseUrl = QUrl(QStringLiteral("https://snapchatreverse.jaku.tv/vc/v1"));
    QNetworkAccessManager network;
    QNetworkReply *pending = nullptr;
    QElapsedTimer clock;
    QTimer idle; // finishes the pause after an answer
    QList<Wanted> queue; // the newest of each kind: a newer search replaces a waiting one
    QVariantList found;
    QVariantList shelves;
    QString message;
    QString wanted;
    QString currentShelf;
    quint64 epoch = 0; // a newer ask makes an answer still on its way stale
    qint64 pauseMs = 3000;
};
