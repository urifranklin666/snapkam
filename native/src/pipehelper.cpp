#include "pipehelper.h"

#include <QElapsedTimer>
#include <QFile>
#ifdef Q_OS_WIN
#include <windows.h>
#include <atomic>
#include <string>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <vector>

PipeHelper::~PipeHelper()
{
    stop();
}

#ifndef Q_OS_WIN

bool PipeHelper::start(const QString &program, const QStringList &arguments)
{
    stop();
    broken = false;
    announced = false;
    buffer.clear();
    numbers.clear();
    // Writing to a helper that has died must fail, not end this process.
    signal(SIGPIPE, SIG_IGN);
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) != 0)
        return !(broken = true);
    if (pipe2(out, O_CLOEXEC) != 0) {
        close(in[0]);
        close(in[1]);
        return !(broken = true);
    }
    QList<QByteArray> encoded{QFile::encodeName(program)};
    for (const QString &argument : arguments)
        encoded.append(QFile::encodeName(argument));
    std::vector<char *> argv;
    for (QByteArray &part : encoded)
        argv.push_back(part.data());
    argv.push_back(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        execv(argv[0], argv.data());
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (child < 0) {
        close(in[1]);
        close(out[0]);
        return !(broken = true);
    }
    pid = child;
    toHelper = in[1];
    fromHelper = out[0];
    fcntl(toHelper, F_SETFL, fcntl(toHelper, F_GETFL) | O_NONBLOCK);
    fcntl(fromHelper, F_SETFL, fcntl(fromHelper, F_GETFL) | O_NONBLOCK);
    return true;
}

void PipeHelper::stop()
{
    if (toHelper >= 0)
        close(toHelper); // the helper leaves when its input ends
    if (fromHelper >= 0)
        close(fromHelper);
    toHelper = fromHelper = -1;
    if (pid > 0) {
        int status = 0;
        bool gone = false;
        for (int waited = 0; waited < 300 && !gone; waited += 10) {
            gone = waitpid(pid, &status, WNOHANG) != 0;
            if (!gone)
                usleep(10000);
        }
        if (!gone) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
        }
    }
    pid = -1;
}

// Appends what the helper has written, waiting up to `timeoutMs` for something.
bool PipeHelper::readSome(int timeoutMs)
{
    pollfd watch{fromHelper, POLLIN, 0};
    if (poll(&watch, 1, timeoutMs) <= 0)
        return true; // nothing yet
    char chunk[65536];
    const ssize_t got = read(fromHelper, chunk, sizeof chunk);
    if (got > 0) {
        buffer.append(chunk, got);
        return true;
    }
    return got < 0 && (errno == EAGAIN || errno == EINTR);
}

#else // Q_OS_WIN

PipeHelper::PipeHelper() = default;

// Our ends of the two pipes, with an event and an OVERLAPPED each. A read may
// stay pending between calls, so its buffer lives here too.
struct PipeHelper::WindowsPipes {
    HANDLE process = nullptr;
    HANDLE toHelper = INVALID_HANDLE_VALUE, fromHelper = INVALID_HANDLE_VALUE;
    OVERLAPPED reading{}, writing{};
    bool readPending = false;
    char chunk[65536];
    WindowsPipes()
    {
        reading.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        writing.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    ~WindowsPipes()
    {
        CloseHandle(reading.hEvent);
        CloseHandle(writing.hEvent);
    }
};

namespace {
std::atomic<unsigned> pipeNumber{0};

// Quotes one argument so that the C runtime's command line parser, which
// Python and most programs use, gives it back unchanged.
std::wstring quoted(const std::wstring &argument)
{
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos)
        return argument;
    std::wstring out = L"\"";
    for (size_t i = 0;; ++i) {
        size_t backslashes = 0;
        while (i < argument.size() && argument[i] == L'\\') {
            ++i;
            ++backslashes;
        }
        if (i == argument.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (argument[i] == L'"')
            out.append(backslashes * 2 + 1, L'\\');
        else
            out.append(backslashes, L'\\');
        out.push_back(argument[i]);
    }
    out.push_back(L'"');
    return out;
}

// One pipe: our end overlapped and not inherited, the helper's end inheritable.
bool makePipe(bool helperReads, HANDLE &ours, HANDLE &theirs)
{
    const std::wstring name = L"\\\\.\\pipe\\snapkam-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                              std::to_wstring(pipeNumber++);
    ours = CreateNamedPipeW(name.c_str(),
                            (helperReads ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND) | FILE_FLAG_OVERLAPPED |
                                FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, nullptr);
    if (ours == INVALID_HANDLE_VALUE)
        return false;
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    theirs = CreateFileW(name.c_str(), helperReads ? GENERIC_READ : GENERIC_WRITE, 0, &inherit, OPEN_EXISTING, 0, nullptr);
    if (theirs == INVALID_HANDLE_VALUE) {
        CloseHandle(ours);
        ours = INVALID_HANDLE_VALUE;
        return false;
    }
    return true;
}
} // namespace

bool PipeHelper::start(const QString &program, const QStringList &arguments)
{
    stop();
    broken = false;
    announced = false;
    buffer.clear();
    numbers.clear();
    auto pipes = std::make_unique<WindowsPipes>();
    HANDLE helperIn = INVALID_HANDLE_VALUE, helperOut = INVALID_HANDLE_VALUE, helperErr = nullptr;
    const auto closeTheirs = [&] {
        for (HANDLE handle : {helperIn, helperOut})
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
        if (helperErr)
            CloseHandle(helperErr);
    };
    if (!makePipe(true, pipes->toHelper, helperIn) || !makePipe(false, pipes->fromHelper, helperOut)) {
        closeTheirs();
        for (HANDLE handle : {pipes->toHelper, pipes->fromHelper})
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
        return !(broken = true);
    }
    // The helper's errors go where ours do, when we have somewhere to send them.
    const HANDLE ourErr = GetStdHandle(STD_ERROR_HANDLE);
    if (ourErr && ourErr != INVALID_HANDLE_VALUE)
        DuplicateHandle(GetCurrentProcess(), ourErr, GetCurrentProcess(), &helperErr, 0, TRUE, DUPLICATE_SAME_ACCESS);

    // Only these handles go to the helper, so that two helpers started at
    // once cannot hold each other's pipes open.
    HANDLE inherited[3] = {helperIn, helperOut, helperErr};
    const DWORD inheritedCount = helperErr ? 3 : 2;
    SIZE_T listSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &listSize);
    std::vector<char> listMemory(listSize);
    auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(listMemory.data());
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = helperIn;
    startup.StartupInfo.hStdOutput = helperOut;
    startup.StartupInfo.hStdError = helperErr;
    bool listed = InitializeProcThreadAttributeList(list, 1, 0, &listSize) &&
                  UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                            inheritedCount * sizeof(HANDLE), nullptr, nullptr);
    startup.lpAttributeList = list;

    const std::wstring path = QString(program).replace('/', '\\').toStdWString();
    std::wstring line = quoted(path);
    for (const QString &argument : arguments)
        line += L" " + quoted(argument.toStdWString());
    PROCESS_INFORMATION started{};
    const BOOL created = listed && CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, TRUE,
                                                  CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
                                                  nullptr, nullptr, &startup.StartupInfo, &started);
    if (listed)
        DeleteProcThreadAttributeList(list);
    closeTheirs();
    if (!created) {
        CloseHandle(pipes->toHelper);
        CloseHandle(pipes->fromHelper);
        return !(broken = true);
    }
    CloseHandle(started.hThread);
    pipes->process = started.hProcess;
    pid = int(started.dwProcessId);
    windows = std::move(pipes);
    return true;
}

void PipeHelper::stop()
{
    if (windows) {
        // A pending read must finish or be cancelled before its buffer goes.
        for (HANDLE handle : {windows->toHelper, windows->fromHelper}) {
            CancelIoEx(handle, nullptr);
        }
        DWORD ignored = 0;
        if (windows->readPending)
            GetOverlappedResult(windows->fromHelper, &windows->reading, &ignored, TRUE);
        CloseHandle(windows->toHelper); // the helper leaves when its input ends
        CloseHandle(windows->fromHelper);
        if (WaitForSingleObject(windows->process, 300) != WAIT_OBJECT_0) {
            TerminateProcess(windows->process, 1);
            WaitForSingleObject(windows->process, INFINITE);
        }
        CloseHandle(windows->process);
        windows.reset();
    }
    pid = -1;
}

// Appends what the helper has written, waiting up to `timeoutMs` for something.
bool PipeHelper::readSome(int timeoutMs)
{
    if (!windows)
        return false;
    DWORD got = 0;
    if (!windows->readPending) {
        ResetEvent(windows->reading.hEvent);
        if (!ReadFile(windows->fromHelper, windows->chunk, sizeof windows->chunk, nullptr, &windows->reading) &&
            GetLastError() != ERROR_IO_PENDING)
            return false; // the helper has gone
        windows->readPending = true;
    }
    const DWORD waited = WaitForSingleObject(windows->reading.hEvent, DWORD(std::max(0, timeoutMs)));
    if (waited == WAIT_TIMEOUT)
        return true; // nothing yet; the read stays pending
    windows->readPending = false;
    if (waited != WAIT_OBJECT_0 || !GetOverlappedResult(windows->fromHelper, &windows->reading, &got, FALSE))
        return false;
    buffer.append(windows->chunk, qsizetype(got));
    return true;
}

bool PipeHelper::writeAll(const QByteArray &data, int timeoutMs)
{
    QElapsedTimer clock;
    clock.start();
    qsizetype sent = 0;
    while (sent < data.size()) {
        DWORD wrote = 0;
        ResetEvent(windows->writing.hEvent);
        if (!WriteFile(windows->toHelper, data.constData() + sent, DWORD(data.size() - sent), nullptr, &windows->writing) &&
            GetLastError() != ERROR_IO_PENDING)
            return false;
        const int left = timeoutMs - int(clock.elapsed());
        if (WaitForSingleObject(windows->writing.hEvent, DWORD(std::max(0, left))) != WAIT_OBJECT_0) {
            CancelIoEx(windows->toHelper, &windows->writing);
            GetOverlappedResult(windows->toHelper, &windows->writing, &wrote, TRUE);
            return false;
        }
        if (!GetOverlappedResult(windows->toHelper, &windows->writing, &wrote, FALSE))
            return false;
        sent += qsizetype(wrote);
    }
    return true;
}

#endif // Q_OS_WIN

bool PipeHelper::ready(int waitMs)
{
    if (announced)
        return !broken;
    if (broken || pid <= 0)
        return false;
    QElapsedTimer clock;
    clock.start();
    while (true) {
        const qsizetype end = buffer.indexOf('\n');
        if (end >= 0) {
            for (const QByteArray &part : buffer.left(end).trimmed().split(' '))
                numbers.append(part.toInt());
            buffer.remove(0, end + 1);
            announced = true;
            return true;
        }
        const int left = waitMs - int(clock.elapsed());
        if (buffer.size() > 256 || !readSome(std::max(0, left))) {
            broken = true;
            stop();
            return false;
        }
        if (left <= 0 && buffer.indexOf('\n') < 0)
            return false;
    }
}

bool PipeHelper::exchange(const QByteArray &request, QByteArray &answer, qsizetype answerSize, int timeoutMs)
{
    if (broken || !announced || pid <= 0)
        return false;
    QElapsedTimer clock;
    clock.start();
    const auto fail = [&] {
        broken = true;
        stop();
        return false;
    };
#ifdef Q_OS_WIN
    if (!writeAll(request, timeoutMs))
        return fail();
#else
    qsizetype sent = 0;
    while (sent < request.size()) {
        const int left = timeoutMs - int(clock.elapsed());
        pollfd watch{toHelper, POLLOUT, 0};
        if (left <= 0 || poll(&watch, 1, left) <= 0)
            return fail();
        const ssize_t wrote = write(toHelper, request.constData() + sent, size_t(request.size() - sent));
        if (wrote > 0)
            sent += wrote;
        else if (wrote < 0 && errno != EAGAIN && errno != EINTR)
            return fail();
    }
#endif
    while (buffer.size() < answerSize) {
        const int left = timeoutMs - int(clock.elapsed());
        if (left <= 0 || !readSome(left))
            return fail();
    }
    answer = buffer.left(answerSize);
    buffer.remove(0, answerSize);
    return true;
}
