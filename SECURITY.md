# Security Policy

## Supported versions

| Version | Supported |
| --- | --- |
| `main` (latest commit) | yes |
| Older commits / forks | best effort only |

xyzroot supports Android API 26+ (`arm64-v8a`, `armeabi-v7a`, `x86`,
`x86_64`) and Linux host builds on x86_64 and aarch64.
Android API levels below 26 are not supported.

## Reporting a vulnerability

Please do **not** open a public issue for a vulnerability.

Use GitHub's private vulnerability reporting on this repository:
[Report a vulnerability](https://github.com/vxyzview/xyzroot/security/advisories/new).
If private reporting is unavailable, open a minimal public issue asking the
maintainer for a private channel and do not include exploit details.

Please include:

- affected commit/version, ABI, Android or kernel version;
- a minimal reproducer or exact command line;
- impact and any known workaround;
- logs or a stack trace, if available.

Reports are reviewed as soon as possible.
Please allow time for a fix and
a coordinated disclosure before publishing details.

## Security model

xyzroot is a **rootless path-translation and identity-faking engine**, not a
privilege boundary.
It is designed to run an untrusted or semi-trusted Linux userland inside an
Android app without gaining root or changing the device's global filesystem
view.

- The guest runs with the same uid and kernel privileges as the Android app.
- xyzroot does not grant capabilities, bypass Android's SELinux policy, or
protect the host app's data from the guest.
The guest can use every resource the app's uid can use.
- Path confinement is implemented in userspace and should be treated as
compatibility/isolation between the guest and its configured rootfs, not as a
kernel-enforced sandbox.
- `/proc`, `/sys`, `/dev`, `/system` and `/apex` are passthrough mounts when
bound.
`/proc/self/maps`, `/proc/self/status`, `/proc/self/cmdline` and similar
files describe the engine process.
See [README.md](README.md#compatibility-notes-and-limits).
- In the default 64-bit systrap mode the guest shares the engine process.
A guest can therefore observe the engine's memory mappings; this is expected.
- 32-bit ARM (`armeabi-v7a`) uses the in-process systrap engine with ptrace fallback; 32-bit x86 (`x86`/i386) uses the ptrace engine.

## Hardening notes

- The seccomp-BPF filter validates the syscall architecture and only traps the
  syscalls the engine needs to translate.
It rejects other ABIs.
- Path resolution clamps `..` at the guest root and resolves absolute symlinks
inside the guest root.
- The seccomp trap IP allowlist restricts engine-originated syscalls to the
engine's own executable mappings; it is not a sandbox against the guest
jumping into engine code.
- Use a rootfs and guest binaries you trust.
xyzroot does not scan the guest for malware.
