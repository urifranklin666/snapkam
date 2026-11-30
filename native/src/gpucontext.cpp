#include "gpucontext.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <cstring>

namespace {
bool softwareName(const QString &name)
{
    return name.contains("llvmpipe", Qt::CaseInsensitive) || name.contains("softpipe", Qt::CaseInsensitive) ||
           name.contains("swrast", Qt::CaseInsensitive);
}
}

GpuContext::~GpuContext()
{
    if (!display)
        return;
    // Only this object's own context and surface go. The display is shared by
    // every context in the process: terminating it here would end the context
    // of the next Lens, which is created before the previous one is destroyed.
    if (eglGetCurrentContext() == context)
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (context)
        eglDestroyContext(display, context);
    if (surface)
        eglDestroySurface(display, surface);
}

// Creates a context on one display and records its renderer. Leaves it current on success.
bool GpuContext::tryDisplay(void *candidate)
{
    if (candidate == EGL_NO_DISPLAY || !eglInitialize(candidate, nullptr, nullptr))
        return false;
    EGLConfig config = nullptr;
    EGLint count = 0;
    EGLSurface pbuffer = EGL_NO_SURFACE;
    EGLContext created = EGL_NO_CONTEXT;
    const EGLint contextAttributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
    const EGLint pbufferConfig[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                                    EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    if (eglBindAPI(EGL_OPENGL_ES_API) && eglChooseConfig(candidate, pbufferConfig, &config, 1, &count) && count > 0) {
        const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        pbuffer = eglCreatePbufferSurface(candidate, config, size);
        created = eglCreateContext(candidate, config, EGL_NO_CONTEXT, contextAttributes);
    }
    if (created == EGL_NO_CONTEXT) {
        // Surfaceless fallback: the runner only draws into its own framebuffers.
        const EGLint anyConfig[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
        if (pbuffer != EGL_NO_SURFACE)
            eglDestroySurface(candidate, pbuffer);
        pbuffer = EGL_NO_SURFACE;
        if (eglChooseConfig(candidate, anyConfig, &config, 1, &count) && count > 0)
            created = eglCreateContext(candidate, config, EGL_NO_CONTEXT, contextAttributes);
    }
    if (created == EGL_NO_CONTEXT || !eglMakeCurrent(candidate, pbuffer, pbuffer, created)) {
        if (created != EGL_NO_CONTEXT)
            eglDestroyContext(candidate, created);
        if (pbuffer != EGL_NO_SURFACE)
            eglDestroySurface(candidate, pbuffer);
        return false; // the display stays initialized: another context may be using it
    }
    display = candidate;
    context = created;
    surface = pbuffer;
    rendererName = QString::fromUtf8(reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
    softwareRenderer = softwareName(rendererName);
    return true;
}

bool GpuContext::create(QString &error)
{
    // Prefer a hardware device when the EGL device platform is available.
    const char *clientExtensions = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    const bool devices = clientExtensions && std::strstr(clientExtensions, "EGL_EXT_device_enumeration") &&
                         std::strstr(clientExtensions, "EGL_EXT_platform_device");
    if (devices && qEnvironmentVariableIsEmpty("SNAPCAM_EGL_DEFAULT_DISPLAY")) {
        auto queryDevices = reinterpret_cast<PFNEGLQUERYDEVICESEXTPROC>(eglGetProcAddress("eglQueryDevicesEXT"));
        auto platformDisplay =
            reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
        EGLDeviceEXT list[16];
        EGLint found = 0;
        if (queryDevices && platformDisplay && queryDevices(16, list, &found)) {
            for (EGLint i = 0; i < found; ++i) {
                if (!tryDisplay(platformDisplay(EGL_PLATFORM_DEVICE_EXT, list[i], nullptr)))
                    continue;
                if (!softwareRenderer)
                    return true;
                // Keep looking for hardware; release this software context.
                eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                eglDestroyContext(display, context);
                if (surface)
                    eglDestroySurface(display, surface);
                display = context = surface = nullptr;
            }
        }
    }
    if (tryDisplay(eglGetDisplay(EGL_DEFAULT_DISPLAY)))
        return true;
    error = QStringLiteral("Could not create an OpenGL ES 3 context (EGL error 0x%1).").arg(eglGetError(), 0, 16);
    return false;
}

bool GpuContext::makeCurrent()
{
    return display && eglMakeCurrent(display, surface, surface, context);
}

void GpuContext::doneCurrent()
{
    if (display)
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}
