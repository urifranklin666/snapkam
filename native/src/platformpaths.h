#pragma once

#include <QString>

// Where SnapKam's files are.
//
// A build in the source tree (native/build/snapkam) finds everything under the
// tree, as it always has: tools/, runtime/ and the setup scripts' virtual
// environments. The installed layout, which the Windows installer makes, has
// the program beside tools/, python/ (a private Python) and runtime/ (the
// bundled models), and keeps what it downloads or makes (the Lens catalog,
// Snap's resource files, the face model) in the user's own folder.
namespace Paths {

QString appDir();
// The folder holding tools/ and runtime/.
QString installRoot();
// True for the installed layout: the program beside tools/.
bool packaged();
// Read-only models that ship with SnapKam: installRoot()/runtime.
QString bundledRuntime();
// Where SnapKam writes: $SNAPKAM_RUNTIME, %LOCALAPPDATA%/SnapKam/runtime when
// installed on Windows, and otherwise bundledRuntime().
QString userRuntime();
QString toolPath(const QString &name);
// The Python for a helper set up in runtime/<venv>/venv by its setup script,
// or the bundled one when installed on Windows.
QString helperPython(const QString &venv);
// The Python for the catalog tools (tools/lens_tags.py and the like).
QString systemPython();
// `given` when set. Otherwise the first CoreResources.bundle that exists, from
// a Snap Camera folder in the root, the bundled runtime and the user runtime;
// with none, the user runtime's, where the first-run download puts it.
QString coreResources(const QString &given);
// `given` when set. Otherwise the dlib 68-point model beside the program
// (native/bin/setup-face) or in the user runtime (the first-run download),
// whichever exists; with neither, where it is expected to appear.
QString faceModel(const QString &given);
QString userEffects();
// When installed on Windows, tells the Python tools where to write and where
// the program, face model and resource files are (SNAPKAM_RUNTIME, SNAPKAM_BIN,
// SNAPKAM_FACE_MODEL, SNAPKAM_CORE_RESOURCES). Does nothing in the source tree.
void exportForHelpers();

// Tests: answer as if the program were in `dir`.
void setAppDirForTest(const QString &dir);

} // namespace Paths
