#include "segmenter.h"

#include <QProcess>
#include <chrono>
#include <QPainter>
#include <cstring>

namespace {
const int fullEvery = 15; // frames between looks at the whole frame
}

Segmenter::Segmenter() = default;

Segmenter::~Segmenter()
{
    {
        const std::lock_guard<std::mutex> lock(mutex);
        stop = true;
    }
    changed.notify_all();
    if (worker.joinable())
        worker.join();
}

void Segmenter::start(const QString &program, const QStringList &arguments)
{
    if (!worker.joinable())
        worker = std::thread([this, program, arguments] { run(program, arguments); });
}

int Segmenter::submit(const QImage &frame)
{
    std::unique_lock<std::mutex> lock(mutex);
    if (size.isEmpty() || !failure.isEmpty() || frame.isNull() || busy || !pending.isNull())
        return 0;
    const QSize wanted = size;
    const bool whole = region.isEmpty() || ++sinceFull >= fullEvery;
    if (whole)
        sinceFull = 0;
    const QRectF part = whole ? QRectF(0, 0, 1, 1) : region;
    lock.unlock(); // scaling takes a millisecond or two
    const QRect pixels = QRectF(part.x() * frame.width(), part.y() * frame.height(), part.width() * frame.width(),
                                part.height() * frame.height())
                             .toRect()
                             .intersected(frame.rect());
    QImage scaled = (whole ? frame : frame.copy(pixels))
                        .scaled(wanted, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_RGB888);
    lock.lock();
    if (busy || !pending.isNull())
        return 0;
    pending = std::move(scaled);
    pendingRegion = QRectF(double(pixels.x()) / frame.width(), double(pixels.y()) / frame.height(),
                           double(pixels.width()) / frame.width(), double(pixels.height()) / frame.height());
    canvas = QSize(640, std::max(1, 640 * frame.height() / frame.width()));
    changed.notify_all();
    return produced + 1;
}

QImage Segmenter::collect(int awaited, int waitMs)
{
    std::unique_lock<std::mutex> lock(mutex);
    if (awaited > 0)
        changed.wait_for(lock, std::chrono::milliseconds(waitMs),
                         [&] { return produced >= awaited || !failure.isEmpty() || stop; });
    return latest;
}

QRectF Segmenter::nextRegion(const QImage &mask, const QRectF &looked)
{
    int left = mask.width(), right = -1, top = mask.height(), bottom = -1;
    for (int y = 0; y < mask.height(); ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            if (row[x] > 127) {
                left = std::min(left, x), right = std::max(right, x);
                top = std::min(top, y), bottom = std::max(bottom, y);
            }
    }
    if (right < 0)
        return {};
    // The person's box in fractions of the frame.
    QRectF box(looked.x() + looked.width() * left / mask.width(), looked.y() + looked.height() * top / mask.height(),
               looked.width() * (right - left + 1) / mask.width(), looked.height() * (bottom - top + 1) / mask.height());
    // Room to move before the next look, and the frame's shape so nothing is squeezed.
    const double side = std::clamp(std::max(box.width(), box.height()) * 5 / 3, 0.25, 1.0);
    QRectF grown(box.center().x() - side / 2, box.center().y() - side / 2, side, side);
    grown.moveLeft(std::clamp(grown.left(), 0.0, 1.0 - side));
    grown.moveTop(std::clamp(grown.top(), 0.0, 1.0 - side));
    // Looking at nearly everything gains nothing over the whole frame.
    return side > 0.85 ? QRectF() : grown;
}

int Segmenter::count() const
{
    const std::lock_guard<std::mutex> lock(mutex);
    return produced;
}

QString Segmenter::problem() const
{
    const std::lock_guard<std::mutex> lock(mutex);
    return failure;
}

void Segmenter::run(QString program, QStringList arguments)
{
    const auto fail = [&](const QString &text) {
        const std::lock_guard<std::mutex> lock(mutex);
        failure = text;
        busy = false;
        changed.notify_all();
    };
    const auto stopping = [&] {
        const std::lock_guard<std::mutex> lock(mutex);
        return stop;
    };
    QProcess helper;
    helper.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    helper.start(program, arguments);
    // Reads exactly `count` bytes, giving up after `limitMs` or when asked to stop.
    const auto read = [&](qint64 count, int limitMs, bool line) {
        QByteArray data;
        int waited = 0;
        while (true) {
            data += line ? helper.readLine(64) : helper.read(count - data.size());
            if (line ? data.endsWith('\n') : data.size() == count)
                return data;
            if (stopping() || waited >= limitMs || (helper.state() == QProcess::NotRunning && !helper.bytesAvailable()))
                return QByteArray();
            helper.waitForReadyRead(50);
            waited += 50;
        }
    };
    QSize wanted;
    if (helper.waitForStarted(5000)) {
        const QList<QByteArray> parts = read(0, 60000, true).trimmed().split(' ');
        if (parts.size() == 2)
            wanted = {parts[0].toInt(), parts[1].toInt()};
    }
    if (wanted.isEmpty() || wanted.width() > 4096 || wanted.height() > 4096) {
        if (!stopping())
            fail(QStringLiteral("The segmentation helper did not start."));
    } else {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            size = wanted;
        }
        while (true) {
            QImage frame;
            QRectF looked;
            QSize out;
            {
                std::unique_lock<std::mutex> lock(mutex);
                changed.wait(lock, [&] { return stop || !pending.isNull(); });
                if (stop)
                    break;
                frame = std::move(pending);
                pending = {};
                looked = pendingRegion;
                out = canvas;
                busy = true;
            }
            const int w = wanted.width(), h = wanted.height();
            QByteArray rgb(w * h * 3, Qt::Uninitialized);
            for (int y = 0; y < h; ++y)
                memcpy(rgb.data() + y * w * 3, frame.constScanLine(y), size_t(w) * 3);
            helper.write(rgb);
            const QByteArray answer = read(qint64(w) * h, 5000, false);
            if (answer.isEmpty()) {
                if (!stopping())
                    fail(QStringLiteral("The segmentation helper stopped answering."));
                break;
            }
            QImage mask(w, h, QImage::Format_Grayscale8);
            for (int y = 0; y < h; ++y)
                memcpy(mask.scanLine(y), answer.constData() + y * w, size_t(w));
            // The mask of the part looked at goes into a mask of the whole frame, black elsewhere.
            QImage whole(out, QImage::Format_Grayscale8);
            whole.fill(Qt::black);
            {
                QPainter painter(&whole);
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(QRectF(looked.x() * out.width(), looked.y() * out.height(), looked.width() * out.width(),
                                         looked.height() * out.height()),
                                  mask);
            }
            const QRectF next = nextRegion(mask, looked);
            const std::lock_guard<std::mutex> lock(mutex);
            latest = whole;
            region = next;
            ++produced;
            busy = false;
            changed.notify_all();
        }
    }
    // The helper leaves when its input ends.
    helper.closeWriteChannel();
    if (helper.state() != QProcess::NotRunning && !helper.waitForFinished(1000)) {
        helper.kill();
        helper.waitForFinished(1000);
    }
}
