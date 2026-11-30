#include "pipehelper.h"

#include <QElapsedTimer>
#include <QStandardPaths>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}

int main()
{
#ifdef Q_OS_WIN
    // On Windows "python3" may be the Store's placeholder; "python" is the real one.
    QString python = QStandardPaths::findExecutable("python");
#else
    QString python = QStandardPaths::findExecutable("python3");
#endif
    if (python.isEmpty()) {
        fprintf(stderr, "python3 not found\n");
        return 1;
    }
    // Announces "4 2", then answers every 4 bytes with their first two, reversed.
    static const char echo[] = "import sys\n"
                               "o, i = sys.stdout.buffer, sys.stdin.buffer\n"
                               "o.write(b'4 2\\n'); o.flush()\n"
                               "while True:\n"
                               "    r = i.read(4)\n"
                               "    if len(r) < 4: break\n"
                               "    o.write(bytes([r[1], r[0]])); o.flush()\n";
    {
        PipeHelper helper;
        QByteArray answer;
        check(!helper.ready() && !helper.exchange("abcd", answer, 2, 100), "nothing works before the start");
        check(helper.start(python, {"-c", echo}), "the helper starts");
        check(helper.ready(10000) && helper.header() == QList<int>({4, 2}), "the announcement is read");
        check(helper.exchange("abcd", answer, 2, 2000) && answer == "ba", "a request is answered");
        check(helper.exchange("wxyz", answer, 2, 2000) && answer == "xw", "and the next one");
        check(!helper.failed(), "nothing failed");
    }
    {
        // Each argument reaches the helper as it was given, whatever it holds:
        // Windows passes one command line that the helper splits again.
        const QStringList given{"a b", QString::fromUtf8("Jos\xc3\xa9 \xc3\x91"), "q\"uote", "ends\\", ""};
        static const char same[] = "import sys\n"
                                   "o, i = sys.stdout.buffer, sys.stdin.buffer\n"
                                   "o.write(b'1 1\\n'); o.flush()\n"
                                   "wanted = ['a b', 'Jos\\u00e9 \\u00d1', 'q\"uote', 'ends\\\\', '']\n"
                                   "i.read(1)\n"
                                   "o.write(b'y' if sys.argv[1:] == wanted else repr(sys.argv[1:])[:1].encode()); o.flush()\n";
        PipeHelper helper;
        QByteArray answer;
        check(helper.start(python, QStringList{"-c", same} + given) && helper.ready(10000), "the helper starts with awkward arguments");
        check(helper.exchange("?", answer, 1, 5000) && answer == "y", "arguments with spaces and accents arrive intact");
    }
    {
        // A helper that stops answering is given up on within the time allowed.
        PipeHelper helper;
        helper.start(python, {"-c", "import sys, time\nsys.stdout.write('4 2\\n'); sys.stdout.flush()\ntime.sleep(30)\n"});
        check(helper.ready(10000), "the silent helper announces itself");
        QByteArray answer;
        QElapsedTimer clock;
        clock.start();
        check(!helper.exchange("abcd", answer, 2, 150) && helper.failed(), "a silent helper fails the request");
        check(clock.elapsed() < 2000, "within the time allowed");
        check(!helper.exchange("abcd", answer, 2, 150), "and stays failed");
    }
    {
        PipeHelper helper;
        helper.start("/nonexistent/program", {});
        check(!helper.ready(3000) && helper.failed(), "a program that cannot run is reported");
    }
    {
        PipeHelper helper;
        helper.start(python, {"-c", "import sys; sys.exit(3)"});
        check(!helper.ready(5000) && helper.failed(), "a helper that exits is reported");
    }
    if (failures == 0)
        printf("pipe helper tests passed\n");
    return failures ? 1 : 0;
}
