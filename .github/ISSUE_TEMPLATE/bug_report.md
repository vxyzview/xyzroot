---
name: Bug report
about: Report a crash, wrong result, build failure or Android/API compatibility issue
title: "[bug] "
labels: bug
assignees: ""

## Environment

- xyzroot commit/version:
- Device or emulator (model, Android version, API level):
- ABI (`arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`):
- Build mode (dynamic, static, debug, host):
- Compiler/NDK version:

## Reproduction

Exact command line:

```bash
# paste command here
```

Guest command / minimal reproducer:

```sh
# paste here
```

## Expected behavior

## Actual behavior

Include full stdout, stderr and exit code:

```text
# paste here
```

## Mode checks

- Does `XYZROOT_NO_SECCOMP=1` change it?
- Does `XYZROOT_NO_SYSTRAP=1` change it?
- Does `XYZROOT_DEBUG=1` show anything relevant?

## Additional context

`/proc/version`, rootfs details, logs, core dump notes, etc.
