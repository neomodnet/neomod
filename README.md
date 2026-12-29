# neomod
[![win-multiarch](https://github.com/neomodnet/neomod/actions/workflows/win-multiarch.yml/badge.svg)](https://github.com/neomodnet/neomod/actions/workflows/win-multiarch.yml)
[![linux-multiarch](https://github.com/neomodnet/neomod/actions/workflows/linux-multiarch.yml/badge.svg)](https://github.com/neomodnet/neomod/actions/workflows/linux-multiarch.yml)
[![linux-aarch64](https://github.com/neomodnet/neomod/actions/workflows/linux-aarch64.yaml/badge.svg)](https://github.com/neomodnet/neomod/actions/workflows/linux-aarch64.yaml)
[![web-wasm32](https://github.com/neomodnet/neomod/actions/workflows/web-wasm32.yml/badge.svg)](https://github.com/neomodnet/neomod/actions/workflows/web-wasm32.yml)
[![macos-arm64](https://github.com/neomodnet/neomod/actions/workflows/macos-arm64.yml/badge.svg)](https://github.com/neomodnet/neomod/actions/workflows/macos-arm64.yml)

This is a third-party fork of McKay's [McOsu](https://store.steampowered.com/app/607260/McOsu/).

If you need help, contact `kiwec` or `spec.ta.tor` on Discord, either by direct message or on [the neomod server](https://discord.com/invite/YWPBFSpH8v).

### Building

The recommended way to build (and the way releases are made) is using gcc/gcc-mingw.

- (Only necessary if manually adding/removing sources) For all *nix systems, run `./autogen.sh` in the top-level folder (once) to generate the build files.
- Create and enter a build subdirectory; e.g. `mkdir build && cd build`
- On Linux, for Linux -> run `../configure`, then `make install`
  - This will build and install everything under `./dist/bin-$arch`, configurable with the `--prefix` option to `configure`
- On Linux/WSL, for Windows -> run ` ../configure --host=x86_64-w64-mingw32`, then `make install`

For an example of a GCC (Linux) build on Debian, see the [Linux](https://github.com/neomodnet/neomod/blob/master/.github/workflows/linux-multiarch.yml) Actions workflow (and [associated](https://github.com/neomodnet/neomod/blob/9c49f3f0d8924989092252ece4aeb9dec3f0c8bd/.github/workflows/docker/Dockerfile) [scripts](https://github.com/neomodnet/neomod/blob/9c49f3f0d8924989092252ece4aeb9dec3f0c8bd/.github/workflows/docker/build.sh)).

For an example of a MinGW-GCC build on Arch Linux, see the [Windows](https://github.com/neomodnet/neomod/blob/master/.github/workflows/win-multiarch.yml) Actions workflow.

Also note: you can run the `make compile-commands` target from your build folder to set up a `compile_commands.json` database compatible with `clangd`.

---

For debugging convenience, you can also do an **MSVC** build with **CMake** on **Windows**, by running `buildwin64.bat` (`--debug` for a debug build) in `cmake-win` from a Visual Studio developer command prompt. Besides Visual Studio with its C++ CMake tools, you'll need:

- [Python 3](https://www.python.org/downloads/windows/)
- [Git for Windows](https://git-scm.com/download/win), also used for applying the dependency patches (`winget install Git.Git`)
- The [NASM](https://www.nasm.us/) assembler (`winget install NASM.NASM`)
- The [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows), for `glslc`, `spirv-cross` and `dxc` which generate the shaders (`winget install KhronosGroup.VulkanSDK`)

Configuring also downloads and builds the dependencies, so the first run takes a while.
