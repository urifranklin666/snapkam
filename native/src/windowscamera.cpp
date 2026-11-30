#include "windowscamera.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QObject>
#include <windows.h>

namespace {
QString &testDir()
{
    static QString dir;
    return dir;
}

QString dllPath()
{
    const QString dir = testDir().isEmpty() ? QCoreApplication::applicationDirPath() : testDir();
    // A 64-bit SnapKam loads the 64-bit camera; the 32-bit DLL is for 32-bit apps.
    return QDir(dir).filePath(sizeof(void *) == 8 ? "snapkam-camera64.dll" : "snapkam-camera32.dll");
}

// The class ID in windows/camera/snapkam_camera.cpp, which the installer registers.
const wchar_t registration[] = L"CLSID\\{6B2A47B0-5C1E-4F43-9C38-2D7E1A9B5E10}\\InprocServer32";

void *symbol(void *library, const char *name)
{
    return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(library), name));
}
} // namespace

void WindowsCamera::setDllDirForTest(const QString &dir)
{
    testDir() = dir;
}

WindowsCamera::~WindowsCamera()
{
    stop();
    if (library)
        FreeLibrary(static_cast<HMODULE>(library));
}

bool WindowsCamera::installed() const
{
    if (!QFile::exists(dllPath()))
        return false;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, registration, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    RegCloseKey(key);
    return true;
}

bool WindowsCamera::start(QSize size, QString &error)
{
    stop();
    if (!installed()) {
        error = QObject::tr("The SnapKam camera is not installed. Reinstall SnapKam.");
        return false;
    }
    if (!library)
        library = LoadLibraryW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(dllPath()).utf16()));
    using Create = void *(__cdecl *)(int, int, float);
    const auto create = library ? reinterpret_cast<Create>(symbol(library, "scCreateCamera")) : nullptr;
    deleteCamera = library ? reinterpret_cast<void (*)(void *)>(symbol(library, "scDeleteCamera")) : nullptr;
    sendFrame = library ? reinterpret_cast<void (*)(void *, const void *)>(symbol(library, "scSendFrame")) : nullptr;
    if (!create || !deleteCamera || !sendFrame) {
        error = QObject::tr("The SnapKam camera is not installed. Reinstall SnapKam.");
        return false;
    }
    // A frame rate of 0: every frame goes out at once, paced by SnapKam itself.
    camera = create(size.width(), size.height(), 0.0f);
    if (!camera) {
        error = QObject::tr("Another program is already sending to the SnapKam camera.");
        return false;
    }
    frameSize = size;
    return true;
}

void WindowsCamera::send(const QImage &frame)
{
    if (!camera || frame.isNull())
        return;
    QImage picture = frame.size() == frameSize ? frame : frame.scaled(frameSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    picture = picture.convertToFormat(QImage::Format_BGR888);
    const qsizetype row = qsizetype(frameSize.width()) * 3;
    if (picture.bytesPerLine() == row) {
        sendFrame(camera, picture.constBits());
        return;
    }
    // Rows padded by QImage are packed for the camera.
    QByteArray packed(row * frameSize.height(), Qt::Uninitialized);
    for (int y = 0; y < frameSize.height(); ++y)
        memcpy(packed.data() + row * y, picture.constScanLine(y), size_t(row));
    sendFrame(camera, packed.constData());
}

void WindowsCamera::stop()
{
    if (camera && deleteCamera)
        deleteCamera(camera);
    camera = nullptr;
}
