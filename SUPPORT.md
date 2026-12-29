# Support

Thanks for using xyzroot.

## Read first

- [README.md](README.md) — build, usage, architecture, supported platforms, benchmarks and compatibility limits.
- [SECURITY.md](SECURITY.md) — security model and private vulnerability reporting.
- [CONTRIBUTING.md](CONTRIBUTING.md) — build/test workflow and contribution rules.

## Getting help

Open a GitHub issue and include:

- xyzroot commit/version, device or emulator API level and ABI;
- exact command line and guest command;
- full stdout/stderr and exit code;
- whether `XYZROOT_NO_SECCOMP=1` or `XYZROOT_NO_SYSTRAP=1` changes the result;
- a minimal reproducer if possible.

For a **security vulnerability**, do not open a public issue.
Use [private vulnerability reporting](https://github.com/vxyzview/xyzroot/security/advisories/new) as described in [SECURITY.md](SECURITY.md).

## Supported scope

xyzroot targets Android API 26+ (`arm64-v8a`, `armeabi-v7a`, `x86`,
`x86_64`) and Linux host builds on x86_64, aarch64 and 32-bit ARM (AArch32 compatibility).
Android API < 26 is
not supported.
The shipping target for xyzterm is `arm64-v8a`.
