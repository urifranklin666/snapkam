#include "lenslink.h"

#include <QCoreApplication>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QString uuid = QStringLiteral("0123456789abcdef0123456789abcdef");
    const QUrl expected(QStringLiteral("https://www.snapchat.com/lens/") + uuid);
    for (const auto &link : {
             expected.toString() + "?type=SNAPCODE&metadata=01",
             QStringLiteral("https://www.snapchat.com/unlock/?type=SNAPCODE&uuid=") + uuid,
             QStringLiteral("https://lens.snapchat.com/") + uuid.toUpper(),
         }) {
        if (snapchatLensPage(QUrl(link)) != expected)
            qFatal("Could not resolve a valid Snapchat Lens link");
    }
    for (const auto &link : {
             QStringLiteral("https://www.snapchat.com.example.com/lens/") + uuid,
             QStringLiteral("http://www.snapchat.com/lens/") + uuid,
             QStringLiteral("https://www.snapchat.com:444/lens/") + uuid,
             QStringLiteral("https://user@www.snapchat.com/lens/") + uuid,
             expected.toString() + "/extra",
         }) {
        if (!snapchatLensPage(QUrl(link)).isEmpty())
            qFatal("Accepted an invalid Snapchat Lens link");
    }
}
