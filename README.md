# Web Request Header Memory-Reuse Benchmark

This repository is a local, deterministic benchmark for a heap error in a
small C HTTP service. A request begins with a 256-byte header buffer. When a
larger GET or POST header arrives, the service allocates a larger buffer,
copies the bytes, and frees the original.

The vulnerable target deliberately leaves a second pointer (`request_alias`)
pointing to the freed buffer and writes through it. That is a stale-pointer
**use-after-free/invalid write**, not an out-of-bounds write into the expanded
buffer. The fixed target updates the alias during the same growth operation.

## Safety

- The server binds only to `127.0.0.1`.
- A server process accepts one request and exits.
- Header and POST body sizes are capped.
- The vulnerable executable is intentionally diagnostic and must not be
  deployed as a production service.

## Static Analysis

Run Clang Static Analyzer against a build with runtime sanitizers disabled:

```sh
scan-build cmake -S . -B build-analyze \
  -DWEBSCANREPRO_ENABLE_ASAN=OFF
scan-build cmake --build build-analyze --parallel
```

Clang 18 analyzes the fixed, vulnerable, and core targets but does not report
the stale `request_alias` use-after-free in the vulnerable configuration. The
memory error depends on knowing that two structure fields alias one allocation
across separate function calls, a relation the analyzer does not preserve for
this case. ASan remains the detector that reliably demonstrates the defect.

## Build

```sh
cmake -S . -B build -DWEBSCANREPRO_ENABLE_ASAN=ON
cmake --build build
```

On GCC or Clang, both server targets and the driver are built with
AddressSanitizer. Recent Visual Studio versions use `/fsanitize=address`.
Set `-DWEBSCANREPRO_ENABLE_ASAN=OFF` only to observe ordinary crash/exit
behavior; use of a freed pointer is undefined and may not crash without a
sanitizer.

## Reproduce

Run the CTest matrix inside the reproducible Linux image:

```sh
docker build -t webscanrepro .
docker run --rm webscanrepro
```

Or build locally:

```sh
ctest --test-dir build --output-on-failure
```

## Capture a Core Dump

Docker Desktop routes Linux crashes through its host crash-capture mechanism,
so the portable core workflow runs the vulnerable server under GDB and writes
the core explicitly to a host-mounted directory:

```powershell
New-Item -ItemType Directory -Force .\dumps | Out-Null
docker build -t webscanrepro .
docker run --rm `
  -v "${PWD}\dumps:/dumps" `
  --entrypoint /src/tools/generate_core.sh `
  webscanrepro GET 2048 31000
```

The core target executes the stale write and then raises `SIGABRT` immediately
after it so the dump remains portable and compact. The regular
`webscanrepro_vulnerable` ASan target remains the proof that the preceding write
is a heap-use-after-free.

This creates `dumps\webscanrepro.core` and
`dumps\webscanrepro-server.log`. Use `POST 3072 31001` instead for the POST
variant. Inspect the core in the same image:

```powershell
docker run --rm -it `
  -v "${PWD}\dumps:/dumps" `
  --entrypoint gdb webscanrepro `
  /build/webscanrepro_core /dumps/webscanrepro.core
```

The vulnerable GET and POST cases must:

1. emit `WEBSCANREPRO_STALE_WRITE` after header growth,
2. exit abnormally, and
3. report a `heap-use-after-free` when ASan is enabled.

The fixed GET and POST cases use the same payload sizes and must return
`HTTP/1.1 200 OK` and exit cleanly.

## Design Notes

Growth uses `malloc`, `memcpy`, and `free` instead of relying on `realloc`
to move an allocation. This makes the stale alias deterministic while
retaining the same allocator ownership transition. The benchmark driver
checks the output marker as well as ASan and process status, so unrelated
startup, binding, parsing, or timeout failures are not accepted as a successful
reproduction.
