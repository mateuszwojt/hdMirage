# hdMirage

This repository contains a render delegate for Hydra using the Mirage renderer.

## Building

Make sure that you have Mirage built **and installed** (not just built - see
below for why) before compiling this project, then point CMake at both the
USD root and the Mirage install prefix:

```
mkdir build && cd build
cmake -Dpxr_DIR=/opt/local/USD -DCMAKE_PREFIX_PATH=/path/to/mirage/install ..
make && make install
```

hdMirage finds Mirage via `find_package(Mirage CONFIG REQUIRED)`, resolved
against `CMAKE_PREFIX_PATH` (or `-DMirage_DIR=/path/to/mirage/install/lib/cmake/Mirage`
directly). This means Mirage itself must have been *installed*
(`cmake --install . --prefix /path/to/mirage/install` from its own build
directory), not just built - a bare build tree has no `MirageConfig.cmake`
for `find_package` to locate.

### GPU (Vulkan/Slang) backend runtime requirements

The Mirage renderer's GPU backend (`Mirage::VulkanRenderer`, the default -
see the `mirage:renderBackend` render setting below) loads its shaders
through a live Slang compiler session at runtime, not from precompiled
bytecode alone. This means, at minimum:

- **The Mirage install prefix must stay where it was when Mirage was
  installed and not be deleted or moved.** hdMirage (and anything else
  linking `Mirage::Mirage`) resolves the Slang runtime dylibs
  (`libslang.dylib` and friends, installed to the prefix's `lib/`) via an
  rpath baked into the exported `Mirage::Mirage` CMake target.
- **In practice, set `DYLD_LIBRARY_PATH=/path/to/mirage/install/lib`
  explicitly - it is required, not just a fallback, for the realistic
  usdview/usdrecord/Python-hosted case.** Confirmed empirically: a plain C++
  executable that links `Mirage::Mirage` directly resolves everything via the
  baked rpath alone, with no env vars set, even in a fully stripped
  environment (`env -i`). But `usdview`/`usdrecord` load `hdMirage.dylib` via
  `dlopen()` from a Python process, which then transitively loads
  `libslang.dylib`, which itself loads `libslang-compiler*.dylib` and other
  sibling dylibs - and macOS's dyld does not reliably walk that second-level
  `@rpath` reference back through `libslang.dylib`'s own rpath when the whole
  chain started from a `dlopen()` inside an unrelated host process. Without
  `DYLD_LIBRARY_PATH` set, plugin registration fails outright with a
  `dlopen(...): Library not loaded: @rpath/libslang-compiler...` error before
  hdMirage's own GPU-unavailable fallback logic ever gets a chance to run.
- The `.slang` shader sources themselves are installed to
  `/path/to/mirage/install/share/mirage/kernels/slang/`, and Mirage's search
  paths are baked to look there (in addition to the Mirage source tree, for
  local development builds) - so, again, the install prefix must stay put.

If the GPU backend fails to initialize for any reason (missing install
prefix, no Vulkan-capable device, etc.), hdMirage logs a `TF_WARN` explaining
the likely cause and falls back to the CPU backend automatically - it will
never silently produce a black or blank image because of this. True
relocatable packaging (bundling the shader sources and Slang runtime dylibs
alongside `hdMirage.dylib` itself, independent of where Mirage was installed)
is not implemented - this is a known, deliberate limitation, not a bug.

### Render settings

hdMirage exposes two Hydra render settings (configurable via
`HdRenderDelegate::SetRenderSetting`, or your USD host's render-settings UI
if it exposes arbitrary delegate settings):

- `mirage:renderBackend` (string, default `"gpu"`): `"gpu"` tries the Vulkan
  backend first, falling back to CPU if unavailable (see above); any other
  value (e.g. `"cpu"`) forces the CPU backend.
- `mirage:maxSamples` (int, default `32`): target accumulated-sample count
  before a render buffer is reported as converged.

## Rendering in `usdview`

Set the `PXR_PLUGINPATH_NAME` env var pointing to the resources directory, where the `plugInfo.json` resides, **and** `DYLD_LIBRARY_PATH` pointing at the Mirage install prefix's `lib/` (see above - required for usdview/usdrecord specifically, not optional):

```
export PXR_PLUGINPATH_NAME=builddir/output/hdMirage/resources
export DYLD_LIBRARY_PATH=/path/to/mirage/install/lib
```

Open `usdview`:

```
usdview /path/to/file.usd
```

Switch the Renderer to Mirage.

