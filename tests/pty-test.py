#!/usr/bin/env python3
import errno
import os
import pty
import select
import sys
import time

engine, rootfs = sys.argv[1], sys.argv[2]


def read_until(fd, needle, timeout=8.0):
    if isinstance(needle, str):
        needle = needle.encode()
    data = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if not r:
            try:
                pid, status = os.waitpid(child, os.WNOHANG)
                if pid:
                    break
            except ChildProcessError:
                break
            continue
        try:
            chunk = os.read(fd, 4096)
        except OSError as e:
            if e.errno == errno.EIO:
                break
            raise
        if not chunk:
            break
        data += chunk
        if needle in data:
            return data
    return data


child, fd = pty.fork()
if child == 0:
    os.environ["TERM"] = "xterm"
    os.execv(engine, [engine, "-r", rootfs, "--", "/bin/bash", "-i"])


out = b""
out += read_until(fd, b"# ")
os.write(fd, b"echo PTY_OK\n")
out += read_until(fd, b"PTY_OK")
if b"Stopped" in out:
    print(out.decode(errors="replace"))
    sys.exit(1)
os.write(fd, b"/bin/ttyfg\n")
out += read_until(fd, b"ttyfg-ok")
if b"ttyfg-ok" not in out or b"Stopped" in out:
    print(out.decode(errors="replace"))
    sys.exit(2)
os.write(fd, b"/bin/bash -c 'echo CHILD_OK'\n")
out += read_until(fd, b"CHILD_OK")
if b"CHILD_OK" not in out or b"Stopped" in out:
    print(out.decode(errors="replace"))
    sys.exit(3)
os.write(fd, b"exit\n")
try:
    os.waitpid(child, 0)
except ChildProcessError:
    pass
print("PTY_OK")
