# Worker image prototype

This opt-in path handles scaled `BSML::Utilities::SetImage` requests for URLs,
file URIs and BSML data keys. Base-game sprites, unscaled requests and the
synchronous texture helpers keep their existing behavior. A cache miss is
asynchronous even for embedded data. The public ABI is unchanged.

```cpp
BSML::Utilities::SetImage(
    image, path, true,
    BSML::Utilities::ScaleOptions(512, 512, true, true),
    true, onFinished, onError);
```

The four scale arguments are maximum width, maximum height, preserve aspect
ratio and enable scaling. The first boolean after the path requests the loading
animation. The boolean after the options enables static sprite caching.
Dimensions must be positive and at most 4096. There is no upscaling.
Use `safe_ptr` and check Unity object lifetime in callbacks. Calling
`RemoveImage(path)` also releases all scaled static variants for that path.
Only do this after all consumers have released those sprites.

## Standalone sprite loads

The enabled library exports `BSML_LoadScaledSpriteFileAsync_v1` for native
callers that already have a sprite cache, including Quest-SongCore's
`prototype/bsml-song-covers` branch. Pass a local filesystem path on the main
thread, a maximum edge and the optional cancellation source. The worker opens
the file, decodes the first frame, fits it inside the limit and builds a
compressed mip chain. The caller owns the resulting sprite and texture.

A null task means the request was declined before scheduling and the caller
can use its original loader. An unreadable file, a decode failure or a restart
completes an accepted request with a null sprite. On cancellation or restart
the main thread removes a waiting request by ticket. An in-flight decode can
finish, but its texture is never uploaded. This entry point bypasses the BSML
image cache.

## Build

Run from the Quest-BSML root with the usual QPM dependencies restored, Python
3, Meson, Ninja, CMake, tar and the project's NDK. If Meson is missing, install
it in your Python environment with `python -m pip install meson==1.9.2`.
The preparation step checks SHA-256 hashes and puts the sources and static
dav1d build under `image-pipeline/build`. Rerun it when source pins change.

```powershell
python image-pipeline/prepare.py android
cmake -S . -B image-pipeline/build/quest -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMAKE_DOCS=false -DBSML_IMAGE_PIPELINE=ON
cmake --build image-pipeline/build/quest --parallel 8
```

The output is `image-pipeline/build/quest/libbsml.so`. The switch defaults
to OFF. The existing Android API 24 target includes Android 10 (API 29).
No new shared codec library is needed on the device.

## Host checks

Use an x64 Visual Studio developer shell on Windows. Python needs Pillow
and texture2ddecoder 1.0.6. The fixture generator uses ffmpeg with libaom.

```powershell
python image-pipeline/prepare.py host
python image-pipeline/fixtures.py
cmake -S image-pipeline -B image-pipeline/build/test -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build image-pipeline/build/test
ctest --test-dir image-pipeline/build/test --output-on-failure
python image-pipeline/verify_blocks.py
```

The tests exercise the native queue, decode all five formats from memory,
validate scaled sizes, mip footprints, GIF/WebP timing, malformed inputs and
independently decode the ETC blocks. On a headset, check the same path at two
sizes, rapidly replace a pending image, leave the menu mid-load and restart
the game. Compare frame time and alpha edges with the original path.

## Implementation and limits

* One native worker handles requests in arrival order. A second worker starts
  on demand and takes the newest first-frame file requests up to 256 px per
  edge. Both share a limit of 32 waiting jobs and 32 MiB of queued encoded
  bytes. File jobs queue paths only. Two concurrent decodes can increase peak
  memory, since even a thumbnail can require a full-size source buffer.
  A full queue still declines new work. The game can use its original loader.
* stb_image handles JPEG/PNG. EasyGifReader uses the existing giflib on Quest.
  libwebp and libavif with dav1d handle WebP and AVIF. Input is treated as
  ordinary SDR color. HDR tone mapping, ICC profiles and EXIF rotation are
  outside the prototype.
* The resizer works on straight-alpha sRGB pixels. Opaque textures use ETC1
  and transparent textures use ETC2 RGBA8. Each mip level is generated before
  block compression. Static textures use a complete mip chain. The Unity
  texture becomes non-readable after upload.
* Animated frames use the existing animation controller. They are packed on
  the worker with edge padding and no mips to avoid sampling another frame.
  The existing controller shares animations while in use. The frame cap is
  512 and the atlas must fit in 4096 by 4096. Try a smaller target if it
  does not fit. Source dimensions are capped at 8192 per axis and 16 Mi pixels.
  Individual decoders can allocate temporary storage before all limits are known.
* The worker does no Unity or IL2CPP work. Network retrieval, copying input,
  texture creation, upload, sprite creation and callbacks still use the main
  thread. Large uploads and many animation sprites can still affect a frame.

See `prepare.py` for upstream sources and hashes. Retain upstream license
notices from stb, stb_image_resize, etcpak, giflib/EasyGifReader, libwebp,
libavif (including its bundled libyuv code) and dav1d when redistributing.
