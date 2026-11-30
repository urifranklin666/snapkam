// Needs a GPU or software OpenGL ES 3 (run by bin/test-gpu).
#include "gpucontext.h"

#include <GLES3/gl3.h>
#include <cstdio>
#include <memory>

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
    // The app makes the context of a new Lens before it lets go of the old
    // one's. Destroying the old one must leave the new one usable.
    QString error;
    auto first = std::make_unique<GpuContext>();
    check(first->create(error), "a first context is created");
    first->doneCurrent();
    GpuContext second;
    check(second.create(error), "a second context is created beside it");
    second.doneCurrent();
    first.reset();
    check(second.makeCurrent(), "the second context can still be made current after the first is destroyed");
    check(glGetString(GL_VERSION) != nullptr && glGetError() == GL_NO_ERROR, "and it draws");
    second.doneCurrent();
    // And again, in the order the app goes on switching Lenses.
    for (int i = 0; i < 3; ++i) {
        auto next = std::make_unique<GpuContext>();
        check(next->create(error), "another context is created");
        next->doneCurrent();
        check(second.makeCurrent(), "the kept context stays usable");
        second.doneCurrent();
    }
    if (failures == 0)
        printf("gpu context tests passed\n");
    return failures ? 1 : 0;
}
