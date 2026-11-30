#pragma once

#include <QImage>
#include <QSize>
#include <QString>

// Sends SnapKam's picture to the SnapKam camera (windows/camera), which other
// apps open as an ordinary webcam. Windows only.
//
// The camera DLL is loaded when the camera is first started, from the
// program's own folder, so SnapKam still runs if it is missing. Frames go to
// the DLL's shared memory: rows top first, three bytes a pixel (blue, green,
// red), at the size given to start().
class WindowsCamera {
public:
    WindowsCamera() = default;
    ~WindowsCamera();
    WindowsCamera(const WindowsCamera &) = delete;
    WindowsCamera &operator=(const WindowsCamera &) = delete;

    // True when the DLL is beside the program and registered with Windows.
    bool installed() const;
    // Starts sending at `size` (both sides multiples of four). On failure,
    // `error` says why in words for the window.
    bool start(QSize size, QString &error);
    // Sends one picture, scaled to the size given to start() if it differs.
    void send(const QImage &frame);
    void stop();
    bool running() const { return camera != nullptr; }

    // Tests: look for the DLL in `dir` instead of the program's folder.
    static void setDllDirForTest(const QString &dir);

private:
    void *library = nullptr;
    void *camera = nullptr;
    QSize frameSize;
    void (*deleteCamera)(void *) = nullptr;
    void (*sendFrame)(void *, const void *) = nullptr;
};
