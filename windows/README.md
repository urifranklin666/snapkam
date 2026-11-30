# SnapKam for Windows

SnapKam runs on Windows 10 (version 1809 or later) and Windows 11, on 64-bit
PCs. It is the same app as on Linux: the Lens engine, the built-in effects
and the virtual camera. It comes as one installer, `SnapKam-Setup.exe`.

## Getting the installer

GitHub builds it. Every push to this repository runs the **Windows** workflow
(`.github/workflows/windows.yml`) on GitHub's Windows machines:

1. Open the repository's **Actions** tab and pick the latest **Windows** run.
2. When it has a green tick, download **SnapKam-Setup** under *Artifacts* and
   unzip it.

The newest build that passed is also kept as the **Latest build** prerelease
on the repository's **Releases** page (tag `latest-build`); every push to
`main` or the Windows port branch replaces it.

To publish a numbered release, push a tag such as `v0.1.0`. The same workflow
then attaches `SnapKam-Setup.exe` to a GitHub Release of that tag, with notes
made from the commits. Neither kind is published if SnapKam did not start and
draw its window on GitHub's machine.

The installer is not code-signed. Windows SmartScreen will say "Windows
protected your PC"; choose **More info**, then **Run anyway**. Signing needs a
code-signing certificate.

## Using it

1. Run `SnapKam-Setup.exe`. It asks for administrator rights once, because it
   registers the SnapKam camera with Windows.
2. Open SnapKam from the Start menu. The built-in effects work straight away.
3. For Lenses, choose **Download** at the top of the Lens browser. SnapKam
   fetches the original Snap Camera 1.21.0 installer from the Internet Archive,
   checks that it is exactly that file, keeps only its `CoreResources.bundle`
   folder and deletes the rest. It also fetches dlib's face model. Both go to
   `%LOCALAPPDATA%\SnapKam\runtime`. Snap Camera itself is never installed.
4. Add Lenses as on Linux: **⋮ → Import from Snapchat link…**, or a Lens file.
5. Press **Start virtual camera**, then pick **SnapKam** as the camera in Zoom,
   Discord, Teams, OBS, Chrome, Edge or Firefox.

If a call app opens the SnapKam camera while SnapKam is closed or not
sending, it shows "Start the virtual camera in SnapKam" instead of an error.

Uninstall from **Settings → Apps**. The camera is removed with it. You are
asked whether to keep the downloaded Lens files; your own effects and settings
stay either way.

## What is in it

| Part | Where it comes from |
|---|---|
| `snapkam.exe` | `native/`, built with MinGW-w64 and Qt 6 from MSYS2 |
| EGL and OpenGL ES 3 | ANGLE (`libEGL.dll`, `libGLESv2.dll`), over Direct3D 11 |
| `snapkam-camera64.dll`, `snapkam-camera32.dll` | `windows/camera/`: softcam, patched, as a DirectShow camera named SnapKam |
| `python\` | The Python Software Foundation's Windows Python 3.12 (NuGet), with the helpers' libraries |
| `tools\`, `runtime\` | The face, segmentation and hair helpers and their MediaPipe models |
| `innoextract.exe` | Unpacks the Snap Camera installer during the first-run download |

`THIRD-PARTY.txt` lists every licence. No Snap file, Lens or dlib model is in
the installer.

### The camera

`windows/camera/` builds softcam (MIT) at a pinned commit with
`softcam.patch`. The patch makes the DirectShow BaseClasses build with MinGW,
gives the camera its own name, class ID
(`{6B2A47B0-5C1E-4F43-9C38-2D7E1A9B5E10}`) and shared memory, and makes it
open at 1280×720 with a placeholder when nothing is sending.
`native/src/windowscamera.cpp` loads the DLL and sends each frame. The 32-bit
DLL exists because 32-bit apps load only 32-bit cameras.

DirectShow cameras work on both Windows 10 and 11, which is why this kind was
chosen. The built-in Windows Camera app and some Microsoft Store apps only see
cameras made with Windows 11's own virtual camera system; that could be added
later beside this one.

### Paths

`native/src/platformpaths.cpp` decides where things are. In the installed
layout, the program sits beside `tools\`, `python\` and `runtime\`, and writes
to `%LOCALAPPDATA%\SnapKam\runtime`. In a source tree every path is what it
always was, so the Linux build is unchanged.

## Building by hand

On a Windows PC with [MSYS2](https://www.msys2.org/), open the **UCRT64**
shell and install what the workflow installs:

```bash
pacman -S --needed git make curl mingw-w64-ucrt-x86_64-{gcc,make,pkgconf,qt6-base,qt6-declarative,qt6-multimedia,qt6-shadertools,qt6-svg,qt6-imageformats,qt6-tools,angleproject,egl-headers,gles-headers,libarchive,zstd,duktape,dlib,ntldd,nsis,innoextract,python,python-pip} mingw-w64-i686-gcc
```

Then, from the repository:

```bash
windows/build-msys2.sh
```

That leaves `dist/SnapKam-Setup.exe`, the staged program in `dist/SnapKam/`,
and the Windows checks in `build/windows/tests/`.

## Checks

CI runs, on Windows:

- the pipe, path and download-parsing checks (`build/windows/tests/*-test.exe`);
- the download tool's Python tests;
- a silent install, then the camera tests against the installed DLLs as a 64-
  and a 32-bit app see them (`camera-test64.exe`, `camera-test32.exe`,
  `windowscamera-test.exe`): the camera is listed as SnapKam, opens with the
  placeholder, carries frames the right way up, returns to the placeholder,
  and refuses a second sender;
- an import of the helpers' libraries with the installed Python;
- a smoke run of SnapKam: one effect drawn through ANGLE and a window
  screenshot, uploaded as *smoke-pictures*;
- a silent uninstall, checking that the camera is gone.

On Linux, `windows/check-syntax.sh` compiles every native source for Windows
against Qt's Windows headers, and `windows/camera/build.sh x64|x86 DIR` builds
the camera with the MinGW cross compilers.

## Known limits

- Unsigned, so SmartScreen warns on first run.
- The Windows Camera app and some Store apps do not see DirectShow cameras.
- The Lens browser's preview pictures and kinds are not made on Windows yet
  (`tools/lens_thumbnails.py` and `tools/lens_tags.py` need FFmpeg and a
  reference portrait); Lenses still load and draw.
- The browser starts empty, as on Linux: Lenses are added by link or file.
- The first-run download relies on the Internet Archive keeping a copy of the
  Snap Camera 1.21.0 installer. If it cannot find one, it says so. A mirror
  can be listed in `tools\snap-sources.txt` in the install folder (one URL a
  line); whatever it serves is checked against the same fingerprint.
- ANGLE is a different driver from Mesa, so a few Lenses may draw differently
  than on Linux until checked against the reference pictures.
- 64-bit x86 only; no ARM64 build.
