#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <memory>

// A helper process that answers fixed-size requests on its standard input
// with fixed-size answers on its standard output, after announcing itself
// with one line of numbers (tools/face_landmarks.py --serve, for example).
//
// Plain pipes and poll() (on Windows, named pipes with overlapped reads and
// writes), so it can be used from whichever thread draws the frame. Not safe
// for two threads at once.
class PipeHelper {
public:
#ifdef Q_OS_WIN
    PipeHelper(); // out of line: the Windows state is complete only in pipehelper.cpp
#else
    PipeHelper() = default;
#endif
    ~PipeHelper();
    PipeHelper(const PipeHelper &) = delete;
    PipeHelper &operator=(const PipeHelper &) = delete;
    // Starts the program. Returns at once; ready() says when it has announced itself.
    bool start(const QString &program, const QStringList &arguments);
    bool started() const { return pid > 0; }
    // True once the announcement line has arrived; its numbers are in header().
    // Waits up to `waitMs` for it.
    bool ready(int waitMs = 0);
    const QList<int> &header() const { return numbers; }
    // Sends `request` and reads exactly `answerSize` bytes. After a failure or
    // a timeout the helper is stopped, since its stream can no longer be trusted.
    bool exchange(const QByteArray &request, QByteArray &answer, qsizetype answerSize, int timeoutMs);
    bool failed() const { return broken; }
    void stop();

private:
    bool readSome(int timeoutMs);
#ifdef Q_OS_WIN
    struct WindowsPipes;
    std::unique_ptr<WindowsPipes> windows;
    bool writeAll(const QByteArray &data, int timeoutMs);
#endif
    int pid = -1, toHelper = -1, fromHelper = -1;
    bool announced = false, broken = false;
    QByteArray buffer;
    QList<int> numbers;
};
