# Everything SDK (vendored)

The Everything search client SDK is compiled directly into DevHound, so the executables do not
ship or load any DLL.

- Upstream: https://www.voidtools.com/Everything-SDK.zip
- Files:
  - `include/Everything.h`
  - `ipc/Everything_IPC.h`
  - `src/Everything.c`
- License: MIT (see the copyright notice at the top of `src/Everything.c`)

`src/Everything.c` is added to each DevHound target and built with `UNICODE`/`_UNICODE` defined.
`src-*/main.cpp` defines `EVERYTHINGUSERAPI` before including `Everything.h` so the SDK
declarations bind to the in-binary definitions instead of an imported DLL.

If the voidtools Everything client is not running, every SDK call returns an error and DevHound
falls back to its own parallel disk scan. Programs that merely share the name "Everything" are not
compatible because the IPC is specific to voidtools Everything.
