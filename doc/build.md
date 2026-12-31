# Build and distribution

Build with Git, Make, CMake 3.19 or later, Ninja, and the C and C++
toolchains for the selected target. Packaging also requires `zip`.
The vector store and ANN index do not require a model or server.

## Build

```sh
make
make all
```

The default target is native. Run `make linux/aarch64`, for example,
to build one specific target. The [Makefile](../Makefile) defines the
supported Linux, Windows, macOS, iOS, Android and WebAssembly targets.

Apple cross-builds use osxcross, Android builds use the NDK, and
WebAssembly uses Emscripten. Install the corresponding compiler and
SDK before building each platform.

Git dependencies are declared in [manifest.json](../manifest.json)
with exact tags or full commit IDs. The resolver acquires the
checkouts under `lib/kaisarcode/` and ordinary builds synchronize
them before compiling. Use `make deps` to synchronize without building.
Local modifications and unrelated checkouts are rejected rather than
overwritten. There is no automatic update to newer releases.

## Validate

Build the corresponding target before running its tests:

```sh
make
make test
make windows/x86_64
make test wine
make wasm/wasm32
make test wasm
```

Native tests use the compiled library and CLI, Windows tests use Wine,
and WebAssembly tests use Emscripten and Node.js. Tests compile their
own harness; they do not rebuild the product. Run `kcs .` to validate
the project conventions.

## Package

```sh
make dist
make dist all
```

The first command packages the current native build. The second
packages the available current target builds without recompiling.
Archives are written to `dist/embdex-<platform>-<architecture>.zip`.

Each archive contains an `embdex/` directory with the appropriate
executable, libraries, public headers, and dependency licenses.
Native CLI packages can be extracted and run without installing a
database server. Keep bundled runtime libraries alongside the
executable. Use the static libraries and headers for C or iOS
integration, and the JavaScript and WebAssembly files for browser
applications.

`make clean` removes generated build and distribution artifacts,
including the generated artifacts in the declared dependency
checkouts. It does not fetch, reset or remove dependency sources.
