#!/usr/bin/env python3
import errno
import os
import pty
import select
import sys
import time

engine, rootfs, ttyfg = sys.argv[1], sys.argv[2], sys.argv[3]
native = engine == "native"


def read_until(fd, needle, timeout=8.0):
    if isinstance(needle, str):
        needle = needle.encode()
    data = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if not r:
            try:
                pid, _ = os.waitpid(child, os.WNOHANG)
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


def fail(code, output):
    print(output.decode(errors="replace"))
    try:
        os.kill(child, 9)
    except ProcessLookupError:
        pass
    try:
        os.waitpid(child, 0)
    except ChildProcessError:
        pass
    sys.exit(code)


child, fd = pty.fork()
if child == 0:
    os.environ["TERM"] = "xterm"
    if native:
        os.execv("/bin/bash", ["bash", "-i"])
    else:
        os.execv(engine, [engine, "-r", rootfs, "--", "/bin/bash", "-i"])

time.sleep(0.4)
out = b""
os.write(fd, b'echo PTY_"OK"\n')
out += read_until(fd, b"PTY_OK")
if b"PTY_OK" not in out or b"Stopped" in out:
    fail(1, out)
os.write(fd, (ttyfg + "\n").encode())
out += read_until(fd, b"ttyfg-ok")
if b"ttyfg-ok" not in out or b"Stopped" in out:
    fail(2, out)
os.write(fd, b"/bin/bash -c 'echo CHILD_\"OK\"'\n")
out += read_until(fd, b"CHILD_OK")
if b"CHILD_OK" not in out or b"Stopped" in out:
    fail(3, out)
os.write(fd, b"exit\n")
try:
    os.waitpid(child, 0)
except ChildProcessError:
    pass
print("PTY_OK")
