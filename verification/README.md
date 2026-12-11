# Auxiliary independent service core check (not part of the repository)

Configure from this directory or pass its path to CMake:

```powershell
cmake -S . -B build -DNEXUSWASM_SOURCE_DIR=P:/projects/NexusWasm -DCMAKE_BUILD_TYPE=Debug -DBUILD_SHARED_LIBS=OFF
cmake --build build
ctest --test-dir build --output-on-failure
```

Set `BUILD_SHARED_LIBS=ON` and use a separate build directory to test the shared service core.
This only builds `Service.cpp`, the identity probe and core tests, not the native Wasmtime integration.
The full project acceptance commands remain in CHANGES.md. The delivery-only harness is optional.
