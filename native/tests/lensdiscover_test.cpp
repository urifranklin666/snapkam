#include "lensdiscover.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <cstdio>
#include <cstdlib>
#include <functional>

// The Discover page's archive client, against a server of our own: what it
// asks for, what it makes of the answers, and what it says when an answer is
// refused. No network, no real archive.

namespace {
int failures = 0;
void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}

struct Stub : QObject {
    QTcpServer server;
    QHash<QTcpSocket *, QByteArray> buffers;
    bool broken = false;
    QString lastPath;
    QByteArray lastBody;

    Stub()
    {
        server.listen(QHostAddress::LocalHost, 0);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (auto *socket = server.nextPendingConnection())
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        });
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1/vc/v1").arg(server.serverPort()); }
    void read(QTcpSocket *socket)
    {
        QByteArray &buffer = buffers[socket];
        buffer += socket->readAll();
        const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;
        const QByteArray head = buffer.left(headerEnd);
        const qsizetype lengthAt = head.indexOf("Content-Length: ", Qt::CaseInsensitive);
        qsizetype length = 0;
        if (lengthAt >= 0)
            length = head.mid(lengthAt + 16).split('\r').first().trimmed().toLongLong();
        if (buffer.size() < headerEnd + 4 + length)
            return;
        lastBody = buffer.mid(headerEnd + 4, length);
        const QByteArray line = head.split('\r').first();
        lastPath = QString::fromLatin1(line.split(' ').value(1).split('?').first());
        buffers.remove(socket);

        QByteArray answer;
        if (broken) {
            answer = "HTTP/1.1 500 Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        } else if (lastPath.endsWith("/categories")) {
            const QJsonArray items{
                QJsonObject{{"id", "funny"}, {"title", "Funny"}, {"lens_count", 3}, {"description", "Laughter"}},
                QJsonObject{{"id", "jakudonate"}, {"title", "Donate"}, {"lens_count", 0}, {"description", "Please"}},
            };
            answer = json(QJsonObject{{"items", items}});
        } else if (lastPath.endsWith("/top") || lastPath.endsWith("/search") || lastPath.endsWith("/lenses")) {
            const QJsonArray lenses{
                QJsonObject{{"unlockable_id", "14271707234"}, {"lens_name", "*Wiggly Hotdog"},
                            {"user_display_name", "Ann"}, {"thumbnail_media_poster_url", "https://example/one.jpg"},
                            {"standard_media_url", "https://example/one.mp4"}, {"icon_url", "https://example/one.png"},
                            {"snapcode_url", "https://example/one-snap.png"}, {"deeplink", "https://example/one"},
                            {"lens_status", "Live"}},
                QJsonObject{{"unlockable_id", 2}, {"lens_name", "Two"}, {"user_display_name", "Bob"},
                            {"icon_url", "https://example/two.png"}},
            };
            answer = json(QJsonObject{{"lenses", lenses}});
        } else {
            answer = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        socket->write(answer);
        socket->disconnectFromHost();
    }
    static QByteArray json(const QJsonObject &object)
    {
        const QByteArray body = QJsonDocument(object).toJson(QJsonDocument::Compact);
        return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
               + QByteArray::number(body.size()) + "\r\n\r\n" + body;
    }
};

bool waitFor(const std::function<bool()> &done, int milliseconds = 5000)
{
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < milliseconds)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    Stub stub;
    LensDiscover discover;
    discover.useArchive(QUrl(stub.base()), 0);

    discover.top();
    check(waitFor([&] { return !discover.busy() && discover.results().size() == 2; }), "the popular Lenses arrive");
    check(stub.lastPath.endsWith("/top"), "from the top endpoint");
    QVariantMap first = discover.results().at(0).toMap();
    check(first.value("id").toString() == "14271707234", "an id");
    check(first.value("name").toString() == "Wiggly Hotdog", "a name without the archive's star");
    check(first.value("creator").toString() == "Ann", "a creator");
    check(first.value("poster").toString() == "https://example/one.jpg", "the poster picture");
    check(first.value("video").toString() == "https://example/one.mp4", "the preview clip");
    const QVariantMap second = discover.results().at(1).toMap();
    check(second.value("id").toString() == "2", "a numeric id becomes a string");
    check(second.value("poster").toString() == "https://example/two.png", "the icon stands in without a poster");

    discover.search("hot dog");
    check(waitFor([&] { return !discover.busy() && discover.query() == "hot dog" && discover.results().size() == 2; }),
          "a search arrives");
    check(stub.lastPath.endsWith("/search"), "from the search endpoint");
    check(stub.lastBody.contains("hot dog"), "with the words in the body");

    discover.category("funny");
    check(waitFor([&] { return !discover.busy() && discover.shelf() == "funny"; }), "a shelf's Lenses arrive");
    check(stub.lastPath.endsWith("/lenses"), "from the shelf endpoint");

    discover.loadCategories();
    check(waitFor([&] { return discover.categories().size() == 2; }), "the shelves arrive");
    check(discover.categories().at(0).toMap().value("count").toInt() == 3, "with their counts");

    stub.broken = true;
    discover.search("anything");
    check(waitFor([&] { return !discover.busy() && discover.results().isEmpty(); }), "a refused answer leaves no Lenses");
    check(discover.status().contains("Could not reach"), "and says so");

    discover.clear();
    check(discover.results().isEmpty() && discover.query().isEmpty() && discover.shelf().isEmpty(), "clearing empties the page");

    if (failures)
        return 1;
    printf("lens discover tests passed\n");
    return 0;
}
