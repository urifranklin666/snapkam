# SnapKam preview

SnapKam is a Linux desktop camera client. It previews a local camera or
a synthetic test pattern and can publish 1280×720 video to a V4L2 loopback
device for OBS and other applications.

## Build and run

Install Duktape 2 with its development files, a C++17 compiler, Make, pkg-config, the Qt 6 development and runtime
modules for Quick, Quick Controls, and Multimedia, the Qt Quick Dialogs runtime
module, `qmake6`, and the libarchive, EGL, and OpenGL ES 3
development packages. Install FFmpeg for virtual camera output. Build and run
from the extracted archive directory or workspace root.

```sh
./native/bin/build -j4
./native/bin/test
./native/build/snapkam --test-pattern
```

`--still IMAGE` starts with a picture in place of the camera, for demonstrations
and for pictures of the interface (`SNAPCAM_SCREENSHOT=FILE.png` saves one and
quits; `SNAPCAM_SCREENSHOT_DELAY` sets the wait in milliseconds and
`SNAPCAM_START_TAB=effects` the page shown; `SNAPCAM_WINDOW_SIZE=1440x900` holds
the window at that size, which a tiling desktop then floats; the video area is
only drawn on a real display).

Select a camera from the source menu. The client prefers capture modes that
cover 720p. It scales smaller camera frames to 720p if the device only offers
lower resolutions.

## Virtual camera

Install `v4l2loopback` for your running kernel and `v4l2-ctl`. Create a dedicated
loopback on an unused device number. This example uses `/dev/video10`.

```sh
sudo modprobe v4l2loopback
sudo v4l2loopback-ctl add -n 'SnapKam' -x 1 /dev/video10
./native/build/snapkam --output-device /dev/video10
```

In OBS, add a Video Capture Device (V4L2) source and select **SnapKam**.
If OBS times out between camera updates, close its source, run the command
below, and reopen the source. Frame repetition can keep the output active
between fresh frames. The camera and renderer determine the fresh frame rate.

```sh
v4l2-ctl -d /dev/video10 -c sustain_framerate=1
```

## Optional effects

The source archive includes the native code and regression tests. Camera
preview, the test pattern, and the virtual camera work with these files and the
build dependencies above. Select **Import Lens…** to open or switch between
supported local Snapchat Lens `.zip` and `.asset` archives. The current Lens stays active if
an import fails. You can also load a supported archive at startup with
`--lens-archive`, or supply a compatible 256×16 Lens Studio LUT PNG with
`--color-lut`.

Use **Paste Lens link…** to resolve a Snapchat share link and try downloading
the corresponding archive from the Snap Camera community archive. Playback
requires an available archive and effects the native renderer supports.

Tracked effects also need a compatible dlib 68-point predictor and the landmark
triangle lists from a local `CoreResources.bundle`. `./native/bin/setup-face`
can build dlib and download the published predictor for eligible use. Its
training data has a noncommercial restriction. Use `--face-model` and
`--core-resources` to point to compatible local files. General Lens scripting
and arbitrary archive playback are unsupported.

### Experimental GPU post effects

The live preview and virtual camera draw Lenses with the GPU engine
described below, using the archive's own shaders and scripts. `--cpu-engine`
selects the older CPU renderer instead. With `--render-frame` the CPU
renderer is used unless `--gpu-engine` is given.

The window lists the Lenses of the local catalog with a search and
favorites. `python3 tools/lens_thumbnails.py` draws their preview pictures
into `runtime/lens-thumbnails`. Lenses that draw
through a person mask get one per frame from `tools/segment.py --serve`,
which the app starts by itself once `tools/setup-segmentation` has been run.
Hair Lenses paint over the wearer's own hair before the wig is drawn, from a
hair mask made by `tools/hair_mask.py --serve` (run `tools/setup-hair-mask`
once); without it the wig is worn over the hair. With `--gpu-post-effects`
give the mask as `--segmentation-mask hair=MASK.png`.
Faces are found and followed with MediaPipe's face detector and 468-point
face mesh model once `tools/setup-face-landmarks` has been run (it downloads
the two models and a runtime into `runtime/face-landmarks`); without it, or with
`SNAPCAM_NO_FACE_MESH=1`, the dlib landmark model is used, which loses a
turned head.
3D objects bound to the head (glasses, hats and the like) are drawn,
skinned meshes, key-framed animations and sprites placed in 3D included.
Objects that need body, world or device tracking are not drawn.
A click on the preview is a tap for the Lens: many switch modes on it.

Three things use files of the local `CoreResources.bundle`, read as they
are and never copied:

- Face stretch and head-bound objects use its Candide model.
- Lenses that draw on the tracked face itself (make-up, blood, eye shadow)
  use its face mesh and the small network that fits it
  (`TrackingData/Mesh_V3`). Without those files a coarse stand-in built
  from the tracked points is drawn.
- Eyeballs and eye colour use its eyeball positions. They are placed
  looking straight out of the head: the gaze is not followed.

`--gpu-post-effects` draws an archive's enabled post effects with the archive's
own shaders in a headless OpenGL ES 3 context. It needs the engine shader
headers from a local `CoreResources.bundle` and works on single frames only.

```sh
./native/build/snapkam --gpu-post-effects --render-frame input.png \
    --save-frame output.png --lens-archive lens.zip \
    --core-resources "/path/to/CoreResources.bundle"
```

It prints each camera, the effects it drew or skipped, and the visuals it
does not draw yet, and exits with status 3 if any effect was skipped. Effects
are drawn per camera into that camera's render target. Add `--face-model`
with the dlib predictor to also draw face masks, face substitution and retouch
over the tracked face. `--time` picks the frame of animated textures. `--frames N` draws N frames
1/30 second apart with render targets kept between them and saves the last.
`--run-scripts` runs the Lens's scripts (Duktape): startup, then update
events once per frame. It applies the material values and enabled states
they set; it needs the Duktape library and ends
the process if scripts run over 10 seconds. `--set MATERIAL.property=v[,v...]`
replaces a material value by hand. `--segmentation-mask KIND=FILE` supplies
the mask for cameras that draw through a segmentation mask; without it such
a camera is drawn unmasked and reported. `tools/setup-segmentation` and
`tools/segment.py` make a body mask for an image. Screen-space Image components are drawn; Images placed in 3D are not.
`--tap-frame N` (with `--frames`) taps the middle of the picture before frame N.
`./native/bin/test-gpu <archive> <bundle>/scenarium` compares the lookup and
vignette passes, the whole frame in camera order, and each face effect with
the CPU renderer.

## Preview release checks

- Build and run the tests from an extracted source archive on a clean Linux
  environment. Launch the test pattern and verify a 1280×720 headless render.
- On a desktop with OBS, verify 720p from a real camera and record the count of
  fresh frames separately from loopback repeats. Check source changes, stopping
  and restarting the virtual camera, and a sustained run with the Lens active.
- With locally supplied face assets, check head turns, tilt, and leaving the
  frame. Run `./native/bin/test-tracking` with the supported Lens archive and a
  640×480 portrait fixture.
- While previewing the test pattern, import a supported Lens and then try an
  invalid archive. Check that the filename and effects stay active after the
  failed import.
- Confirm the distribution permissions for any external assets proposed for a
  future package. The preview source package ships no Lens archives, original
  application files, downloaded predictors, or build binaries.
- Choose a version and publication destination, and publish the reviewed source
  archive with its SHA-256 checksum.

## Lens kinds for the browser

`python3 tools/lens_tags.py` draws every catalog Lens once and writes
`runtime/lens-tags.json`: each Lens's kinds (mask, 3d, warp, eyes,
overlay, filter) and whether the engine draws all of it. The browser's
category chips and its "partial" mark come from this file; without it
every Lens counts as complete and only Home, Favorites and All show.

`SNAPCAM_DUMP_SCRIPTS=<folder>` writes each Lens script, decoded, as it is run (for reading what a Lens does).

## Finding Lenses on archived pages

`tools/lens_scrape.py` (see its `--help`): `index` lists archived
copies of lens.snapchat.com pages, `describe --limit N` reads Lens
names from them, `search TEXT` looks through what was read, `import
CODE...` adds Lenses to the catalog. Requests are spaced out; the
archive is a shared public service.

## Bundled font

The interface is set in Bricolage Grotesque (`native/src/fonts/Bricolage.ttf`), which is
distributed under the SIL Open Font License 1.1; its licence text is in
`native/src/fonts/Bricolage-OFL.txt`.

## Effects of your own

Under **Effects** in the browser are SnapKam's own effects, which go over the picture with
or without a Lens, on everything, the person or the background. "Open my effects folder"
makes `~/.config/snapkam/effects/` with a first effect and a guide; every `.glsl` file there
is listed under "Yours" and redrawn whenever it is saved. To look at one on a still picture:

    native/build/snapkam --try-effect my.glsl in.png out.png [0|1|2 [mask.png]]

Up to four effects can be on at once, each with its own place and strength; they are drawn in
the order they were turned on.

Person and Background need the person mask (`tools/setup-segmentation`).
