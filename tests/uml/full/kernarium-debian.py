#!/usr/bin/env python3
"""Boot the complete backend with a disposable overlay of the production Debian."""
import os
from pathlib import Path
import re
import selectors
import shutil
import subprocess
import sys
import time
import tempfile
import runpy
import signal

runner, library, image, destination = map(Path, sys.argv[1:])
destination.mkdir(parents=True, exist_ok=True)
data = Path(tempfile.mkdtemp(prefix='harmosail-kernarium-'))
disk = data / ('harmosail-vm-kernarium' + image.suffix)
subprocess.run(['cp', '--reflink=auto', image, disk], check=True)
env = dict(os.environ, HARMOSAIL_DATA_DIR=str(data.resolve()),
           HARMOSAIL_TEST_STARTER=disk.name, HARMOSAIL_TEST_MAX_RAM='1',
           HARMOSAIL_TEST_BOOT_OPTION='two-cpus', HARMOSAIL_TEST_MOBILE_INPUT=str(data/'host-control'),
           HARMOSAIL_DESKTOP_FRAME=str(data/'desktop.bgra'),
           HARMOSAIL_GRAPHICS_DIAGNOSTICS='1', VREND_DEBUG='cmd,gles,bgra,khr',
           EGL_PLATFORM='surfaceless', LIBGL_ALWAYS_SOFTWARE='1')
log = bytearray()
with subprocess.Popen([runner, library], env=env, stdin=subprocess.PIPE,
                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, bufsize=0) as guest, selectors.DefaultSelector() as poll:
    poll.register(guest.stdout, selectors.EVENT_READ)
    def until(pattern, start=0, seconds=300):
        deadline = time.monotonic() + seconds
        def console_text():
            # Interactive bash emits bracketed-paste escapes before command output.
            text = bytes(log[start:]).replace(b'\r', b'')
            return re.sub(rb'\x1b\[[0-?]*[ -/]*[@-~]', b'', text)
        while not re.search(pattern, console_text(), re.M):
            if time.monotonic() > deadline or guest.poll() is not None:
                raise RuntimeError('Complete Debian checkpoint failed: ' + str(pattern))
            if poll.select(.2):
                data = os.read(guest.stdout.fileno(), 65536)
                if not data: raise RuntimeError('Complete Debian console closed')
                log.extend(data)
    def command(line, expected, seconds=300):
        start = len(log)
        guest.stdin.write((line + '\n').encode())
        until(expected, start, seconds)
    def desktop_ready():
        frame = data/'desktop.bgra'
        dimensions = data/'desktop.bgra.dimensions'
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            frame.unlink(missing_ok=True)
            dimensions.unlink(missing_ok=True)
            guest.send_signal(signal.SIGUSR1)
            for _ in range(20):
                if poll.select(.1):
                    chunk = os.read(guest.stdout.fileno(), 65536)
                    if not chunk: raise RuntimeError('Guest exited while waiting for desktop frame')
                    log.extend(chunk)
                if dimensions.exists() and frame.exists():
                    raw = frame.read_bytes()
                    (destination/'desktop-last.bgra').write_bytes(raw)
                    (destination/'desktop-last.dimensions').write_text(dimensions.read_text())
                    if dimensions.read_text().split() == ['640', '480'] and len(raw) == 640*480*4:
                        blue, green, red = raw[(100*640+5)*4:][:3]
                        if blue > red+12 and green > red+10:
                            (destination/'desktop.bgra').write_bytes(raw)
                            return
                    break
        raise RuntimeError('Desktop wallpaper did not reach the real scanout')
    try:
        until(rb'debian@debian[^\n]*\$ ')
        command('test "$(getconf _NPROCESSORS_ONLN)" = 2 && echo HS_TWO_CPUS', rb'^HS_TWO_CPUS$')
        command('node --version && npm --version && dsh --version && echo HS_CLI_OK', rb'^HS_CLI_OK$')
        command('node -e "require(\'child_process\').execFileSync(process.execPath,[\'-e\',\'process.exit(0)\']); console.log(\'HS_NODE_CHILD\')"', rb'^HS_NODE_CHILD$')
        runpy.run_path(str(Path(__file__).with_name('access-services.py')))['verify'](command, data/'host-control', data, desktop_ready)
        command('sync; echo HS_SYNC_OK', rb'^HS_SYNC_OK$')
        guest.stdin.write(b'sudo poweroff\n')
        guest.wait(timeout=60)
        log.extend(guest.stdout.read())
        if guest.returncode: raise RuntimeError('Complete Debian shutdown failed')
    except Exception:
        # These fixture-only diagnostics stay in the encrypted build records.
        if guest.poll() is None:
            try:
                command('cat /tmp/hs-capture.log /tmp/desktop-start.log /tmp/hs-launch.log '
                        '~/.local/state/harmosail/weston.log 2>/dev/null; '
                        'cat /tmp/hs-desktop-stderr.log /run/user/1000/harmosail-desktop-fault 2>/dev/null; '
                        'ps -eo pid,comm,state,wchan:30 | grep -E "weston|harmosail|mousepad"; '
                        'sudo journalctl -b -u getty@tty1 -n 80 --no-pager 2>/dev/null; '
                        'echo HS_FAILURE_DIAGNOSTICS', rb'^HS_FAILURE_DIAGNOSTICS$', 15)
            except Exception:
                pass
        raise
    finally:
        guest.kill()
        (destination/'serial.log').write_bytes(log)
        guest.wait()
        shutil.rmtree(data)
print('Complete Kernarium booted Debian with two CPUs and ran the installed CLIs.')
