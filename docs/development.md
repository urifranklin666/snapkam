# Snap Camera Linux

This workspace contains a native Linux camera client and a legacy compatibility
port of Snap Camera 1.21.0. The legacy port runs the original Lens engine under
Wine with Linux camera input, virtual-camera output, and a local archive cache.

## Native Linux preview and virtual camera

The C++/Qt Quick client in `native/` captures and previews a Linux camera or a
synthetic test pattern. It can publish the preview to a dedicated V4L2 loopback
device through FFmpeg. It renders the archived butterfly Lens `45603190879`
with color grading, retouch, vignette, and optional tracked face effects.
The preview, virtual camera, and still renderer use the same Linux pipeline.

See the [native preview release guide](native/RELEASE.md) for source archive
setup and release checks. Build a native source package with
`./native/bin/package-source VERSION OUTPUT_DIRECTORY`.

Install Qt 6 development modules for Qt Quick, Quick Controls and Multimedia,
plus the Qt Quick Dialogs runtime module,
along with `qmake6`, a C++17 compiler, Make, pkg-config, libarchive development files and FFmpeg. Then run:

```bash
./native/bin/build -j4
./native/build/snapkam --test-pattern
```

Choose your webcam from the source menu. The native renderer and virtual camera
output run at 1280×720. The client selects a camera mode that covers 720p,
favoring modes at 29.97 fps or higher and then smaller frames. If the camera
offers only lower resolutions, the client scales Qt's default mode to 720p.
To share the preview in OBS or another application,
create a dedicated loopback device as described below, enter its
path in the client, and select **Start virtual camera**. You can also supply
`--output-device /dev/video10` at launch.

If OBS reports capture timeouts between camera frames, enable frame repetition
on the dedicated Snapcam loopback before opening it in OBS:

```bash
v4l2-ctl -d /dev/video10 -c sustain_framerate=1
```

This repeats the last frame between updates. The rate of new frames still
depends on the camera and renderer.

### Render a Lens color grade

Select **Import Lens…** and choose a local Snapchat Lens `.zip` or `.asset`
archive to apply a supported Lens to the preview and virtual camera. You can switch archives
while the camera is running. If an import fails, the app shows the error and
keeps the active Lens.

Select **Paste Lens link…** to look up a Snapchat share link and try the
corresponding archive from the Snap Camera community archive. A link can
resolve successfully even if its archive is unavailable or the Lens needs
rendering features the native app does not implement.

Click the Ravenous preview or use **Next Lens look** to cycle through the six
looks defined in the archive.

Use `--lens-archive` to load the color grade directly from the cached Lens
`45603190879`, or `--color-lut` to load a standalone 256×16 Lens Studio LUT PNG.
Repacked copies can change ZIP entry order, compression, and exported texture filenames
when the scene references the new paths and retains the verified lookup shader.
The **Color grade** slider controls the blend in the preview and virtual-camera
output.

```bash
./native/build/snapkam --test-pattern \
  --lens-archive server/cache/40220f94b76c43433d79a6cacd7f70f5126057a16a03f5fa359482d273813c1b.asset
./native/bin/test
```

Either input also accepts `--color-mask /path/to/mask.png`. The application
scales the mask to the output frame and uses its red channel to modulate
intensity. Black preserves the input, and full red applies the slider value.

That archive contains `scene.scn`, meshes, scripts, and several GLSL materials.
Its `Files/File79/pass0/lookup.glsl` uses a 16-level RGB cube packed into 16
horizontal blue slices and blends the sampled color with the frame. The native
implementation reproduces that arithmetic with user-selected intensity and an
optional frame-space mask. The client resolves supported components from the scene and implements their
render passes in C++. General Lens scripting and arbitrary archive playback remain unsupported.
Use `./native/build/snapkam --dump-scene scene.scn` to inspect the decoded
object records as JSON.

### Apply the retouch pass

Loading Lens `45603190879` enables its camera retouch at the serialized alpha
of 0.8. The client runs its two blur passes on the scripted 90×160 target,
then smooths, color-grades, and applies the archived vignette. Archive playback
center-crops the camera input to fill the 16:9 output. Change **Retouch** while running, or
pass `--retouch 0.5` to override the archive at startup (`--retouch 0` disables
smoothing). Standalone retouch defaults to zero and uses a quarter-resolution
blur target. Archive LUTs use the original renderer’s lower-left texture
orientation. Standalone LUT PNGs use top-to-bottom green levels.

### Track faces and animate butterflies

Run the optional setup once from the workspace root. It uses an installed
dlib or builds the pinned CPU library with Git and CMake, downloads the
68-landmark predictor with curl, verifies its checksum, and rebuilds the client.
The published predictor uses the iBUG 300-W dataset, whose license excludes
commercial use. [dlib model notes](https://dlib.net/face_landmark_detection_ex.cpp.html)

```bash
./native/bin/setup-face
./native/build/snapkam --lens-archive server/cache/40220*.asset
```

Select a camera and face it. Up to two detected faces receive the archived
skin layers, blush, freckles, face deformation, and three animated butterflies
each. Supply `--face-model /path/to/predictor.dat` for another compatible
68-point model. You can set it at launch and choose the Lens later in the app.
The renderer reads the triangle lists from `Snap Camera/CoreResources.bundle/Landmarks/`
or `runtime/app/CoreResources.bundle/Landmarks/`. Use `--core-resources` to point
to a bundle extracted elsewhere. The native executable runs directly on Linux.

To compare a specific animation phase without opening a camera or window,
supply an input image and an unused output filename. Time is in seconds.

```bash
./native/build/snapkam --lens-archive server/cache/40220*.asset \
  --render-frame portrait.png --time 0.25 --save-frame rendered.png
```

## Run the legacy client on this machine

### Manage the camera and local Lens server

```bash
./native/bin/build -j4
./snapcam --manage
```

Snapcam Manager starts and stops the loopback catalog server and the Wine
client. It selects HiJakk when available, with 720p and Vulkan selected for
the preview. Enter another V4L2 device or `test` to change the source. Virtual
camera output uses the dedicated `/dev/video10` device described below.

Paste a Snapchat Lens link and select **Import Lens**. The importer resolves
the share link, downloads an available archive and its original unlock
metadata from the Snap Camera community archive, and adds them to the local
catalog. The catalog server reads updates without restarting. The Wine
client may need a fresh search or a restart to pick up an imported entry.
Playback depends on archive availability and compatibility with the original
desktop engine.

To import from a terminal, run `./snapcam --import-lens 'SNAPCHAT_SHARE_LINK'`.

To run the original Wine Lens engine against a local catalog, keep its
original archive files in an `assets/` folder alongside the catalog. In the
catalog JSON, use `lenses` for browsing metadata and `unlocks` for the
original unlock records keyed by Lens ID. Set the `asset` field on each
unlock record to the archive filename. The launcher serves that catalog
offline and points the client to the local archive.

```bash
./snapcam --test-pattern --preview-only --software-gl --catalog runtime/ravenous-catalog/catalog.json
```

The example uses a locally prepared Ravenous catalog. Use `--software-gl`
to try Mesa software rendering if the Wine client stalls on a Lens with the
default graphics driver. This flag also uses Qt Quick's software backend to
avoid a blank window on some graphics setups.

Use `--vulkan` in place of `--software-gl` to run the Lens engine's OpenGL
calls on the GPU through Mesa Zink. Add `--gpu-ui` to also render the Qt
preview and controls on the GPU with Qt Quick's basic render loop. Omit
`--gpu-ui` if the window appears blank. This needs Mesa Zink and a working Vulkan driver. For the local
HiJakk feed on `/dev/video3`, use its 720p source resolution:

```bash
./snapcam --preview-only --vulkan --gpu-ui --device /dev/video3 --resolution 720p \
  --catalog runtime/ravenous-catalog/catalog.json
```

The Wine launcher requests 1920×1080 capture and renders and publishes at
that size by default. Use `--resolution 720p` for 1280×720. The test pattern
uses the selected resolution without a physical camera.

On this machine, Wine 11.22 passed the Media Foundation smoke test at both
resolutions with the USB webcam on `/dev/video0`. Ravenous rendered at
1920×1080 with Mesa software OpenGL and a saved portrait. OBS accepted
1920×1080 from `/dev/video10` in a separate test-pattern run, but reported
intermittent capture timeouts. The software renderer may deliver frames
slower than the virtual camera's advertised frame rate.

```bash
./snapcam --device /dev/video0
```

Select **Snap Camera Linux** in your browser, meeting application, or OBS. The output is `/dev/video10`; it is separate from the existing OBS virtual camera. Close Snap Camera or press Ctrl+C in the launching terminal to stop all four helpers.

```bash
./snapcam --test-pattern        # animated input without opening a physical camera
./snapcam --preview-only        # UI and lenses without virtual camera output
./snapcam --offline             # replay previously cached API responses and assets
./snapcam --device /dev/video2  # use another V4L2 input
```

Keep Snap Camera open while using its output. Logs are in `runtime/logs/`.

## Prepare another machine

Requires Linux x86-64, Wine, Python 3.10+, FFmpeg, innoextract, Git, a MinGW-w64 C++ compiler, TrueType fonts, and v4l2loopback for output. On Arch the development dependencies are `wine innoextract mingw-w64-gcc ffmpeg ttf-liberation`; use a v4l2loopback package matching the running kernel.

```bash
./setup.sh /path/to/Snap_Camera_1.21.0.exe
sudo modprobe v4l2loopback
sudo v4l2loopback-ctl add -n 'Snap Camera Linux' -x 1 /dev/video10
./snapcam
```

Device creation is needed again after reboot. The launcher refuses an output device with a different name to avoid replacing another application's stream. It does not unload or reconfigure existing loopback devices.

Supply the original installer yourself. Its MD5 must be `ec0816368314db8a35ddf06784ffadfe`; the patcher additionally requires the exact extracted client SHA-256 and validates all BPS checksums. The installer, proprietary executables, lens assets, and Wine prefix are local runtime files, excluded from source control. Setup leaves the original executable intact and creates `Snap Camera Linux.exe`.

## Implementation

- `tools/patch.py` applies Jaku's BPS patch, redirects the preservation endpoint to loopback, routes Media Foundation imports through our DLLs, selects the older DirectShow output service, replaces its Windows registration checks with success returns, and redirects its pipe to our consumer. Every fixed code patch checks the expected bytes of the supported executable.
- `bridge/camera.cpp` implements the synchronous Media Foundation interfaces used by this client. Linux FFmpeg supplies YUY2 at the selected size over loopback. The Wine reader requests the latest frame on demand. MJPEG is selected when the camera advertises it at the requested size. FFmpeg preserves incoming frame timing. `ReadSample(DRAIN)` returns no queued sample.
- `bridge/output.cpp` receives the application's processed BGR24 frames at the selected size. `bridge/sink.py` flips the bottom-up rows and converts to YUYV for V4L2 at the same resolution.
- `server/server.py` binds only to `127.0.0.1:5645`. It supplies the original client headers to Jaku's API, caches successful JSON responses, rewrites archived asset URLs to loopback HTTP, and caches assets from the fixed `snap-storage.jaku.tv` origin. HTTPS verification stays enabled on the Linux side. No hosts-file edits or trusted-certificate changes are required. The Qt client uses explicit `-platform windows:fontengine=freetype` plus TrueType fonts in the isolated prefix; the environment variable alone was insufficient.
- The server can also use `server/catalog.json` and files in `server/assets/`. The catalog accepts `lenses`, `categories`, and `category_lenses`; only explicitly archived lens records/assets can be served when no cached upstream response exists.

Unknown API routes get 404. Missing remote archive assets get 502 and remain unavailable. Some upstream previews already return 404. Offline mode preserves previously fetched request combinations, not the entire remote lens library. There is no account, S3, MySQL, or public server requirement.

## Validation and limits

Validated on this machine with Wine 11.21:

- Original installer checksum and three BPS integrity checks pass; scripted output exactly matches the manually investigated binary.
- Fourteen Python regression tests cover patch operations/corruption, large lens identifiers, searches, malformed bodies, asset traversal/symlink protection, URL rewriting, offline cached responses/assets, newest-frame delivery for slow consumers, partial-frame rejection, stale-frame timeouts, and capture format selection.
- `tests/camera_smoke.cpp` passes enumeration, activation, presentation descriptors, draining, 30 samples, 2D buffers, and YUY2 stride under Wine.
- Snap's logs confirm Cartoon Style lens `57224890880` loaded and processed 30 frames.
- The physical USB camera at `/dev/video0` also passed an end-to-end check: 30 V4L2 frames were read over two seconds, with 17 distinct frames. No physical-camera images were saved.
- A separate FFmpeg process captured 22 distinct frames from `/dev/video10` over two seconds with the test-pattern input and that lens active. This is an observed roughly 11 fps result, not a claim of 30 fps performance.

```bash
python3 -m unittest discover -s tests -v
./bridge/build.sh
```

The native smoke test requires the camera input service to be running and not already occupied by the UI. Its source is `tests/camera_smoke.cpp`; compile with MinGW using `-lmfplat -lmfuuid -lole32 -luuid` and run from `runtime/app` under the same prefix.

Higher capture/output resolutions, multiple input devices, audio effects, video recording, reconnection after an unexpected pipe failure, and other client versions are not validated. The launcher shuts down the stack if a helper exits. Only one instance is supported. It does not install a Linux kernel camera driver automatically.

## Upstream

Upstream: https://github.com/jaku/SnapCameraPreservation at `758aabc3d5b9c5817bdf2e162b6089ed3506b877`. Its BPS patch and original protocol references informed this implementation. The cloned `upstream/` retains its MIT license. New compatibility/server code is MIT licensed; Snap's application and lens assets retain their original licenses.
