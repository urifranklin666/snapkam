// Windows only, with the SnapKam camera registered (regsvr32):
//   windowscamera-test.exe DIRECTORY_WITH_snapkam-camera64.dll
#include "windowscamera.h"

#include <QColor>
#include <QImage>
#include <QTemporaryDir>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s DIRECTORY_WITH_THE_CAMERA_DLL\n", argv[0]);
        return 2;
    }
    const QSize size(1280, 720);
    {
        QTemporaryDir empty;
        WindowsCamera::setDllDirForTest(empty.path());
        WindowsCamera camera;
        QString error;
        check(!camera.installed(), "without its DLL the camera is not installed");
        check(!camera.start(size, error) && error == "The SnapKam camera is not installed. Reinstall SnapKam.",
              "a missing DLL is reported as not installed");
        check(!camera.running(), "and nothing runs");
    }
    WindowsCamera::setDllDirForTest(QString::fromLocal8Bit(argv[1]));
    WindowsCamera first, second;
    QString error;
    check(first.installed(), "the registered camera is installed");
    check(first.start(size, error) && first.running(), "a sender starts");
    QImage frame(size, QImage::Format_RGBA8888);
    frame.fill(QColor(0xF0, 0x80, 0x20));
    first.send(frame);
    first.send(frame.scaled(640, 360)); // another size is scaled, not refused
    first.send(QImage());               // and nothing is sent for no picture
    check(!second.start(size, error) && error == "Another program is already sending to the SnapKam camera.",
          "second sender refused");
    first.stop();
    check(!first.running(), "a sender stops");
    check(second.start(size, error), "once it has stopped another may start");
    second.stop();
    if (failures)
        return 1;
    printf("windows camera tests passed\n");
    return 0;
}
