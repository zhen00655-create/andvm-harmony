#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check stock Android services and visible activities inside a disposable UML guest."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from io import BytesIO
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import time

from adb_shell.adb_device import AdbDevice
from adb_shell.auth.keygen import keygen
from adb_shell.auth.sign_cryptography import CryptographySigner
from adb_shell.transport.base_transport import BaseTransport

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'scripts'))
from android_milestones import observe, reached


def dial(control, service):
    # On a fresh Actions disk, Android can spend several minutes preparing
    # /data before init starts adbd. Wait for the actual service to listen.
    deadline = time.monotonic() + 900
    while time.monotonic() < deadline:
        control.sendall(service)
        reply, fds, _, _ = socket.recv_fds(control, 1, 1)
        if reply == service and len(fds) == 1:
            return socket.socket(fileno=fds[0])
        for fd in fds:
            os.close(fd)
        if reply != b'X' or fds:
            raise RuntimeError(f'Guest test control closed or sent an invalid reply for {service!r}')
        time.sleep(1)
    raise TimeoutError(f'Guest service {service!r} did not start within 900 seconds')


class PrivateAdb(BaseTransport):
    def __init__(self, control):
        self.control = control
        self.stream = None

    def connect(self, transport_timeout_s):
        self.close()
        self.stream = dial(self.control, b'A')

    def close(self):
        if self.stream:
            self.stream.close()
            self.stream = None

    def bulk_read(self, numbytes, transport_timeout_s):
        self.stream.settimeout(transport_timeout_s)
        data = self.stream.recv(numbytes)
        if not data:
            raise EOFError('Guest adbd disconnected')
        return data

    def bulk_write(self, data, transport_timeout_s):
        self.stream.settimeout(transport_timeout_s)
        self.stream.sendall(data)
        return len(data)


def check_pad(stream, adb, fixtures, output):
    sys.path.insert(0, str(fixtures))
    import gamepad_wire as wire
    from gamepad_families import GenericFamily, NEUTRAL, State

    stream.settimeout(15)
    reader = wire.GuestReader()

    def frames():
        while True:
            data = stream.recv(4096)
            if not data:
                raise EOFError('Gamepad relay closed')
            yield from reader.feed(data)

    events = frames()
    hello = next(events)
    if hello != wire.Hello(wire.PROTOCOL_VERSION, wire.SLOT_COUNT):
        raise RuntimeError(f'Unexpected controller handshake {hello!r}')
    controller = GenericFamily()
    stream.sendall(controller.create_frame(0))
    created = started = False
    try:
        for event in events:
            if isinstance(event, wire.Created):
                if event != wire.Created(0, 0):
                    raise RuntimeError(f'Guest refused UHID create: {event}')
                created = True
            if event == wire.Event(0, 'start'):
                started = True
            if created and started:
                break
        # Ask Android's input diagnostic for the name of this test controller.
        # Its evdev device can appear just after the UHID START notification.
        deadline = time.monotonic() + 15
        while True:
            listing = adb.shell('getevent -p', read_timeout_s=15)
            found = re.search(r'^add device \d+: (/dev/input/event\d+)\r?\n\s*name:\s*"Game Controller"\r?$', listing, re.M)
            if found:
                node = found[1]
                break
            if time.monotonic() >= deadline:
                raise RuntimeError('Test controller missing from getevent: '+listing)
            time.sleep(.5)
        with ThreadPoolExecutor(1) as pool:
            reading = pool.submit(adb.shell, 'timeout 6 getevent -t '+node, read_timeout_s=25)
            pressed = State(buttons=frozenset({'a'}))
            for _ in range(8):
                time.sleep(.22)
                stream.sendall(controller.input_frame(0, pressed))
                time.sleep(.22)
                stream.sendall(controller.input_frame(0, NEUTRAL))
            transcript = reading.result()
        (output/'gamepad-evdev.txt').write_text(transcript)
        for value in ('00000001', '00000000'):
            if not re.search(r'\b0001\s+0130\s+'+value+r'\b', transcript):
                raise RuntimeError('Missing BTN_SOUTH '+value+' in guest evdev output')
        return dict(protocol=hello.version, slots=hello.slots, node=node, button='BTN_SOUTH', press=True, release=True)
    finally:
        stream.sendall(wire.destroy(0))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('runner', 'library', 'system', 'fixtures', 'output'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--boot-complete', action='store_true',
                        help='wait for System UI and launch the stock Settings activity')
    parser.add_argument('--skip-gamepad', action='store_true')
    parser.add_argument('--provision-tools', type=Path,
                        help='pinned Kernarium tools directory for preparing disposable Android userdata')
    args = parser.parse_args()
    if args.boot_complete and not args.provision_tools:
        parser.error('--boot-complete requires --provision-tools')
    args.output.mkdir(parents=True, exist_ok=True)
    result_path = args.output/'android-services.json'
    result_path.unlink(missing_ok=True)
    for stale in ('settings.png', 'welcome.png', 'provision.json', 'settings.txt'):
        (args.output/stale).unlink(missing_ok=True)
    local, guest = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    with tempfile.TemporaryDirectory() as directory, local, guest:
        key = Path(directory)/'instance.key'
        keygen(str(key))
        public = Path(str(key)+'.pub').read_text().split()[0]
        system = args.system.resolve()
        cmd = [args.runner.resolve(), args.library.resolve(), system.parent, system.name,
               'linux', 'mem=2048M', 'rdinit=/init', 'console=tty0', 'con0=fd:0,fd:1',
               'con=null', 'lpj=1000000', 'earlyprintk', 'ubd0=harmosail-data',
               'androidboot.kernarium.adb_auth=1', 'androidboot.kernarium.adb_tcp=0',
               'androidboot.kernarium.adb_key='+public]
        env = dict(os.environ, HARMOSAIL_TEST_SERVICE_FD=str(guest.fileno()))
        local.settimeout(180)
        with (args.output/'android-services-console.txt').open('wb') as serial, \
                subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=serial,
                                 stderr=serial, env=env, pass_fds=[guest.fileno()]) as proc:
            guest.close()
            adb = AdbDevice(PrivateAdb(local))
            try:
                signer = CryptographySigner(str(key))
                # Stock init restarts the early adbd when USB configuration is
                # applied. Reconnect on stream loss, still using the same key.
                for attempt in range(3):
                    try:
                        connected = adb.connect([signer], transport_timeout_s=30,
                                                auth_timeout_s=30, read_timeout_s=40)
                        break
                    except (EOFError, ConnectionError):
                        if attempt == 2:
                            raise
                        adb.close()
                if not connected:
                    raise RuntimeError('Guest rejected the per-instance ADB key')
                identity = adb.shell('id; getenforce; getprop ro.boot.kernarium.adb_auth', read_timeout_s=30)
                (args.output/'adb-identity.txt').write_text(identity)
                if ('uid=2000(shell)' not in identity or identity.splitlines()[-2:] != ['Enforcing', '1']):
                    raise RuntimeError('Unexpected Android shell identity or security state: '+identity)
                receipt = dict(adb_uid=2000, adb_authenticated=True, selinux='Enforcing')
                if not args.skip_gamepad:
                    with dial(local, b'G') as pad:
                        receipt['gamepad'] = check_pad(pad, adb, args.fixtures.resolve(), args.output)
                if args.boot_complete:
                    receipt['framework'] = check_framework(adb, args.output, args.provision_tools)
                    milestones = {}
                    with (args.output/'android-services-console.txt').open(errors='replace') as console:
                        for line in console:
                            observe(milestones, line)
                    (args.output/'android-init.json').write_text(json.dumps(milestones, indent=2)+'\n')
                    if not (reached(milestones, 'boot-complete') and milestones['system_partitions']
                            and milestones['data_partitions']):
                        raise RuntimeError('Incomplete init milestones in the guest serial log')
                result_path.write_text(json.dumps(receipt, indent=2)+'\n')
                print(result_path.read_text())
            except Exception:
                if adb.available:
                    try:
                        details = adb.shell('logcat -d -b crash -t 120; logcat -d -b events -t 500',
                                            transport_timeout_s=30, read_timeout_s=60, timeout_s=75)
                        (args.output/'android-failure-logcat.txt').write_text(details)
                    except Exception as error:
                        print('Could not collect logcat:', error, file=sys.stderr)
                raise
            finally:
                proc.kill()
                adb.close()


def check_framework(adb, output, tools):
    # Debug.isVmapStack() reads the kernel configuration from system_server.
    # On builds that omit it, Android aborts after reporting boot completed.
    config = adb.shell("gzip -dc /proc/config.gz | grep -Ex 'CONFIG_(IKCONFIG_PROC|VMAP_STACK)=y'",
                       read_timeout_s=60)
    (output/'android-kernel-config.txt').write_text(config)
    if set(config.splitlines()) != {'CONFIG_IKCONFIG_PROC=y', 'CONFIG_VMAP_STACK=y'}:
        raise RuntimeError('Android could not read the running kernel configuration: '+config)
    deadline = time.monotonic() + 3600
    with (output/'framework-status.txt').open('w', buffering=1) as log:
        while time.monotonic() < deadline:
            status = adb.shell('getprop sys.boot_completed; pidof system_server; '
                               'pidof com.android.systemui; getenforce', read_timeout_s=60)
            log.write(status + '\n')
            fields = status.strip().splitlines()
            if (len(fields) == 4 and fields[0] == '1' and fields[3] == 'Enforcing'
                    and all(re.fullmatch(r'[1-9][0-9]*', pid) for pid in fields[1:3])):
                break
            time.sleep(15)
        else:
            raise TimeoutError('System UI and system_server did not complete boot')
    adb.shell('input keyevent KEYCODE_WAKEUP', read_timeout_s=60)
    # The stock image gives HOME to SetupWizard until first-run setup finishes.
    # Capture that experience before preparing this disposable test disk.
    sys.path.insert(0, str(tools.resolve()))
    import android_provision

    def shell(command):
        return adb.shell(command, read_timeout_s=90, transport_timeout_s=90).replace('\r', '')

    focus_command = 'dumpsys window displays | grep mCurrentFocus'
    if not android_provision.is_provisioned(shell):
        welcome = 'org.lineageos.setupwizard/org.lineageos.setupwizard.WelcomeActivity'
        deadline = time.monotonic() + 600
        with (output/'welcome-focus.txt').open('w', buffering=1) as log:
            while time.monotonic() < deadline:
                focus = shell(focus_command)
                log.write(focus + '\n')
                if activity_focused(welcome, focus):
                    if capture_activity(adb, focus_command, welcome, output/'welcome.png', log):
                        break
                time.sleep(3)
            else:
                raise RuntimeError('Stock first-boot welcome screen did not become visible')
    changed = android_provision.provision(shell)
    provision = dict(changed=changed, home=android_provision.home_package(shell))
    (output/'provision.json').write_text(json.dumps(provision, indent=2)+'\n')
    activity = launch_settings(adb, output)
    deadline = time.monotonic() + 300
    with (output/'settings-focus.txt').open('w', buffering=1) as log:
        while time.monotonic() < deadline:
            focus = adb.shell(focus_command, read_timeout_s=60)
            log.write(focus + '\n')
            window = settings_window(activity, focus)
            if window:
                size = capture_activity(adb, focus_command, window, output/'settings.png', log)
                if size:
                    return dict(boot_completed=1, system_server_pid=int(fields[1]),
                                system_ui_pid=int(fields[2]), activity=activity,
                                focused_activity=window, display_size=size)
            time.sleep(2)
    raise RuntimeError('No visible Settings homepage in the stock Android guest')


def launch_settings(adb, output):
    settings = adb.shell('am start -W -n com.android.settings/.Settings',
                         transport_timeout_s=150, read_timeout_s=170, timeout_s=180)
    with (output/'settings.txt').open('a') as log:
        log.write(settings + '\n')
    activity = re.search(r'^Activity: (com\.android\.settings/[^\s]+)\s*$', settings, re.M)
    if ('Status: ok' not in settings.splitlines() or not activity or
            canonical_activity(activity[1]) != 'com.android.settings/com.android.settings.homepage.SettingsHomepageActivity'):
        raise RuntimeError('Settings failed to launch: '+settings)
    return activity[1]


def canonical_activity(component):
    package = component.split('/', 1)[0]
    return component.replace('/.', '/' + package + '.', 1)


def activity_focused(activity, focus):
    windows = re.findall(r'mCurrentFocus=Window\{[^}\n]*? ([\w.]+/[\w.$]+)[ }]', focus)
    return any(canonical_activity(window) == canonical_activity(activity) for window in windows)


def settings_window(activity, focus):
    # On the pinned stock image ActivityManager resolves the homepage, while
    # WindowManager can keep the explicit launch component as its window title.
    homepage = 'com.android.settings/com.android.settings.homepage.SettingsHomepageActivity'
    if canonical_activity(activity) == homepage:
        for component in (homepage, 'com.android.settings/com.android.settings.Settings'):
            if activity_focused(component, focus):
                return component
    return None


def capture_activity(adb, focus_command, activity, path, log):
    from PIL import Image
    png = adb.exec_out('screencap -p', decode=False, transport_timeout_s=60,
                       read_timeout_s=90, timeout_s=120)
    after = adb.shell(focus_command, read_timeout_s=60)
    log.write(after + '\n')
    if activity_focused(activity, after):
        with Image.open(BytesIO(png)) as frame:
            low, high = frame.convert('L').resize((64, 48)).getextrema()
            if frame.format == 'PNG' and high-low > 32:
                path.write_bytes(png)
                return list(frame.size)


if __name__ == '__main__':
    main()
