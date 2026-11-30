#pragma once

#include <QImage>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <condition_variable>
#include <mutex>
#include <thread>

// Person masks for a live camera, from a helper process that keeps the model
// loaded (tools/segment.py --serve). The helper first writes a line
// "WIDTH HEIGHT"; after that each WIDTH*HEIGHT*3 bytes of RGB written to it
// are answered with WIDTH*HEIGHT mask bytes, white where a person is.
//
// The helper is driven from a thread of its own, so starting it (loading the
// model takes about a second) never stalls a frame.
class Segmenter {
public:
    Segmenter();
    ~Segmenter();
    Segmenter(const Segmenter &) = delete;
    Segmenter &operator=(const Segmenter &) = delete;
    // Starts the helper. Returns at once; masks follow when it is ready.
    void start(const QString &program, const QStringList &arguments);
    bool started() const { return worker.joinable(); }
    // Hands `frame` to the helper unless it is still busy with an earlier one,
    // waits up to `waitMs` for the answer, and returns the newest mask there
    // is: this frame's when the helper answered in time, otherwise an older
    // one, or a null image before the first.
    QImage segment(const QImage &frame, int waitMs) { return collect(submit(frame), waitMs); }
    // The two halves of segment(), for doing other work while the helper runs.
    // submit() returns the count() the frame's mask will bring, or 0 when the
    // frame was not taken.
    int submit(const QImage &frame);
    QImage collect(int awaited, int waitMs);
    // The part of the frame to look at next, given a mask of the part
    // `looked`: the person's box grown by a third on each side and widened to
    // the frame's shape. Empty (look at everything) when the mask shows nobody.
    static QRectF nextRegion(const QImage &mask, const QRectF &looked);
    // Masks received so far.
    int count() const;
    // Why no more masks will come. Empty while the helper works.
    QString problem() const;

private:
    void run(QString program, QStringList arguments);

    mutable std::mutex mutex;
    std::condition_variable changed;
    std::thread worker;
    QSize size;     // what the helper asked for; empty until it is ready
    QImage pending; // scaled frame, or part of one, waiting for the worker
    // The part of the frame `pending` shows, as fractions of the frame. The
    // model's picture is small (256x144), so a person who fills little of the
    // frame gets a coarse outline. Once a person is found, only the part of
    // the frame around them is sent, and the mask is as fine as that part is
    // small. Every `fullEvery` frames the whole frame is looked at again.
    QRectF pendingRegion;
    QRectF region; // where the person was last; empty looks at the whole frame
    int sinceFull = 0;
    QSize canvas;  // size of the mask handed out, in the frame's shape
    bool busy = false, stop = false;
    QImage latest;
    int produced = 0;
    QString failure;
};
