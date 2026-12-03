# Native ARM64 engine

`libaemu64_<api>.so` runs the guest firmware's own arm64 programs natively on
the phone, and `libbinderd64.so` is the userspace binder driver they talk to.
Both are compiled from the sources here by `build/build_engine.sh`; nothing is
loaded from an installed AEmulator app.

`<api>/run64.c`, `<api>/start.S` and `<api>/bclient.c` come from AEmulator
(https://github.com/uxazu/aemulator), GPL-3.0. `binderd.c` and `bproto.h` are
the common copy. `hal/<api>/` holds the graphics HAL files the engine puts
into a system-only image: the AOSP composer/allocator/mapper services and
libraries, plus AEmulator's software gralloc and hwcomposer. This whole
repository is GPL-3.0; see `LICENSE` at its root.
