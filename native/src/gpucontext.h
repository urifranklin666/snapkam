#pragma once

#include <QString>

// A headless OpenGL ES 3 context for offscreen Lens rendering. It prefers a
// hardware EGL device and falls back to the default display. All GL calls for
// a context must come from the thread that called makeCurrent().
class GpuContext {
public:
    GpuContext() = default;
    ~GpuContext();
    GpuContext(const GpuContext &) = delete;
    GpuContext &operator=(const GpuContext &) = delete;

    bool create(QString &error);
    bool makeCurrent();
    // Unbinds the context so another thread may bind it next.
    void doneCurrent();
    QString renderer() const { return rendererName; }
    bool software() const { return softwareRenderer; }

private:
    bool tryDisplay(void *display);
    void *display = nullptr;
    void *context = nullptr;
    void *surface = nullptr;
    QString rendererName;
    bool softwareRenderer = false;
};
