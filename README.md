<p align="center">
  <img src="docs/screenshots/icon.png" width="96" alt="SnapKam icon">
</p>

<h1 align="center">SnapKam</h1>

<p align="center">
  Lenses and live effects for your camera on Linux and Windows.<br>
  Wear a Lens, stack glitch effects on yourself or your background, and send the result to any video call as a virtual camera.
</p>

![SnapKam with two effects stacked: Glitch Storm on the background and Neon Wire on the person](docs/screenshots/effects.jpg)

## What it does

**Wears Lenses.** SnapKam has its own Lens engine, written from scratch in C++ on the graphics card. It draws Lens packages made for Snap Camera 1.21.0: face masks, makeup, 3D objects on the head, warps, wigs, particles, and full-screen effects, with the Lens's own shaders and scripts.

![A skull face-paint Lens, with favourites and recently worn Lenses beside it](docs/screenshots/lens.jpg)

**Has effects of its own.** 26 built-in effects, from film looks to heavy glitch. Each can go on everything, only on the person, or only on the background. Up to four stack, each with its own place and strength.

**Lets you write your own.** An effect is one small shader file. Drop it in your effects folder and it appears in the list; edit it and the picture updates while you watch.

**Works in every app.** Start the virtual camera and pick "SnapKam" as your camera in OBS, a browser, or a meeting app.

![The Lens browser, with a ventriloquist dummy Lens on](docs/screenshots/browser.jpg)

**Stays out of the way.** The controls fade when you are not using them, the browser folds away with <kbd>Ctrl</kbd>+<kbd>B</kbd>, and on Omarchy the colours follow your desktop theme.

![The stage on its own, with a Lens and a background effect](docs/screenshots/stage.jpg)

## What you need

SnapKam runs on Linux and on Windows. Both are the same app: the Lens engine, the built-in effects and the virtual camera.

- **Linux:** x86-64 with a graphics card that does OpenGL ES 3, plus `v4l2loopback` and FFmpeg for the virtual camera.
- **Windows:** Windows 10 (version 1809 or later) or Windows 11, on a 64-bit PC. The installer brings everything else.
- A camera.
- **Lenses are not included.** Wear one you already have, import a Lens package, or open the **Discover** page: it searches the community archive (Jaku's) for a Lens, shows a preview and imports it. The **✕** on a Lens (shown on hover, and on the one you are wearing) removes it from your library. Discover sends your search words to that archive, and does nothing until you open the page. SnapKam draws with its own resources; the only first-run download is the dlib face model, which cannot be shipped. The built-in effects work straight away.

## Install

### Windows

1. Download `SnapKam-Setup.exe` from the [Releases page](https://github.com/urifranklin666/snapkam/releases) and run it. It asks for administrator rights once, to register the SnapKam camera with Windows.
2. The installer is not code-signed, so Windows SmartScreen says "Windows protected your PC". Choose **More info**, then **Run anyway**.
3. Open SnapKam from the Start menu. Open the **Discover** tab in the Lens browser to find a Lens.

The full guide, with building from source and the known limits, is in the [Windows README](windows/README.md).

### Linux

```sh
git clone https://github.com/urifranklin666/snapkam.git
cd snapkam
native/bin/setup-face          # face tracking library and model, then builds the app
tools/setup-face-landmarks     # finer face tracking
tools/setup-segmentation       # person and background separation
tools/setup-hair-mask          # hides your own hair under a wig Lens
native/build/snapkam
```

Build prerequisites: a C++17 compiler, Make, pkg-config, Qt 6 (Quick, Quick Controls, Multimedia, Quick Dialogs, `qmake6`), Duktape 2, libarchive, zstd, EGL and OpenGL ES 3 development packages, CMake, Python 3.

To move an existing setup, with its Lenses, to another computer:

```sh
native/bin/pack-local --settings      # here: writes dist/snapkam-local.tar
native/bin/unpack-local snapkam-local.tar   # there, inside a fresh clone
```

## Use it in a call

On Windows there is nothing to set up: the installer has already added the camera.

On Linux, create the camera device first:

```sh
sudo modprobe v4l2loopback
sudo v4l2loopback-ctl add -n 'SnapKam' -x 1 /dev/video10
```

Then, on either system, press **Start virtual camera** in SnapKam and choose the SnapKam camera in the other app.

## Write an effect

```glsl
// inverted.glsl
// name: Inverted
vec3 effect(vec2 uv) {
    return mix(pic(uv), 1.0 - pic(uv), uAmount);
}
```

`pic(uv)` is the camera picture, `prev(uv)` the frame before, and `uAmount` the strength slider. Save the file in your effects folder: `~/.config/snapkam/effects/` on Linux, or wherever **Effects → Open my effects folder** takes you on either system. The full guide is in that folder.

## Where it stands

SnapKam is in active development. In the last run over a test catalog of 462 Lenses, 352 drew with nothing left out and 103 drew with some part skipped. Known gaps:

- Hand and body tracking are not supported; Lens parts that follow them are hidden.
- Wigs are drawn but not simulated. Your own hair is painted over under them, which is plainer than the original's bald head.
- The Windows build is new. It has been checked on GitHub's Windows machines, not yet on many real PCs, and a few Lenses may draw differently than on Linux. The Windows Camera app and some Microsoft Store apps do not see the SnapKam camera; Zoom, Discord, Teams, OBS and browsers do. The Lens browser's preview pictures are not made on Windows yet.

## For developers

- [`native/RELEASE.md`](native/RELEASE.md) — build, test and command-line details.
- [`windows/README.md`](windows/README.md) — how the Windows build, camera and installer are made and checked.
- [`docs/development.md`](docs/development.md) — the Wine setup that runs the original client, used as the reference when checking Lens accuracy.

## Credits

**Windows is here because of Toki** ([@xToki420x](https://github.com/xToki420x)). He ported SnapKam to Windows: the build, the SnapKam virtual camera, the installer, the first-run download of Snap's resources, and the checks that prove each one on a Windows machine. Thank you, Toki.

SnapKam is an independent project. It is not made by, affiliated with, or endorsed by Snap Inc. Lenses belong to their creators.

The portrait in the screenshots is NASA's public-domain photograph of astronaut Eileen Collins. The interface typeface is Bricolage Grotesque (SIL Open Font License).

Released under the MIT License.
