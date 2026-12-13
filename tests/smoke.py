#!/usr/bin/env python3
# Smoke test on a pseudo terminal, for CI on Linux and Windows (MSYS2):
# the demo board boots and answers, the menu opens over the session,
# the key overlay shows after ctrl-t, and ctrl-t q quits.
import os, pty, sys, time, select, signal, fcntl, termios, struct

tio = sys.argv[1] if len(sys.argv) > 1 else "build/src/tio"
pid, fd = pty.fork()
if pid == 0:
    os.environ["TERM"] = "xterm-256color"
    os.execv(tio, [tio, "--demo"])
fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 100, 0, 0))
seen = b""

def pump(seconds):
    global seen
    end = time.time() + seconds
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                data = os.read(fd, 65536)
            except OSError:
                return
            if not data:
                return
            seen += data
            if b"\x1b[6n" in data:
                os.write(fd, b"\x1b[1;1R")

def expect(what, seconds, label):
    global seen
    end = time.time() + seconds
    while time.time() < end and what not in seen:
        pump(0.2)
    ok = what in seen
    print(("ok   " if ok else "FAIL ") + label, flush=True)
    if not ok:
        print(seen[-2000:].decode("utf-8", "replace"))
        os.kill(pid, signal.SIGKILL)
        sys.exit(1)
    seen = seen[seen.index(what) + len(what):]

expect(b"root@demo", 30, "the demo board boots to its shell")
os.write(fd, b"uname -a\r")
expect(b"Linux demo", 10, "the board answers")
os.write(fd, b"\x00")
expect(b"Settings", 10, "ctrl-space opens the menu")
expect(b"Baud rate", 5, "the menu shows the settings")
os.write(fd, b"\x1b")
expect(b"\x1b[?1049l", 10, "Esc closes the menu")
os.write(fd, b"\x14")
expect(b"NEXT KEY", 10, "a pause after ctrl-t shows the key overlay")
os.write(fd, b"q")
end = time.time() + 15
status = None
while time.time() < end:
    pump(0.2)
    done, status = os.waitpid(pid, os.WNOHANG)
    if done:
        break
else:
    os.kill(pid, signal.SIGKILL)
code = os.waitstatus_to_exitcode(status) if status is not None else None
print(("ok   " if code == 0 else "FAIL ") + f"ctrl-t q quits (exit {code})")
sys.exit(0 if code == 0 else 1)
