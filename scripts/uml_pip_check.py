"""Compare two guest framebuffer colors at the same point in a real background PiP window."""
import gzip
import json
import re
import secrets
import subprocess
import time

from uml_device_ui import controls, position


def verify_pip(command, write_guest_file, shell, wait, hdc, dest, token):
    from PIL import Image

    bundle = 'cn.garychang.harmonsail'
    path = '/tmp/harmosail-pip-' + token
    remote = '/data/local/tmp/harmosail-pip-' + token + '.jpeg'
    colors = [(180 + secrets.randbelow(50), 40 + secrets.randbelow(45), 20 + secrets.randbelow(45)),
              (30 + secrets.randbelow(50), 155 + secrets.randbelow(60), 115 + secrets.randbelow(55))]
    pid = shell('pidof ' + bundle)

    def click(key):
        nodes = wait(lambda n: key in n, key)
        shell('uitest uiInput click ' + position(nodes[key]))

    def pip_window_open():
        windows = shell('hidumper -s WindowManagerService -a "-a"').splitlines()
        return any(row.lstrip().startswith('pip_window_') and pid in row.split()[:4] for row in windows)

    def close_from_launcher():
        windows = shell('hidumper -s WindowManagerService -a "-a"').splitlines()
        overlay = next(row for row in windows if row.lstrip().startswith('pip_overlay'))
        rect = re.search(r'\[\s*(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s*\]', overlay)
        x, y, width, height = map(int, rect.groups())
        shell(f'uitest uiInput click {x + width//2} {y + height//2}')
        layout = remote + '.json'
        try:
            deadline = time.monotonic() + 6
            while time.monotonic() < deadline:
                if 'saved to' not in shell('uitest dumpLayout -p ' + layout):
                    continue
                nodes = controls(json.loads(shell('cat ' + layout)))
                if 'SCBPipSceneOverlay' in nodes and 'control_exit' in nodes:
                    button = position(nodes['control_exit'])
                    bx, by = map(int, button.split())
                    if x < bx < x + width and y < by < y + height and pip_window_open():
                        shell('uitest uiInput click ' + button)
                        return
                time.sleep(.2)
            raise RuntimeError('system PiP close control was not found in the overlay')
        finally:
            shell('rm -f ' + layout)

    def mission():
        for row in shell('aa dump -l').split('Mission ID #')[1:]:
            if bundle + ':' in row.splitlines()[0]:
                return re.search(r'\bstate #(\w+)', row)[1]
        return ''

    def solid_at(img, x, y, color):
        for dx, dy in [(0, 0), (-8, -8), (8, 8), (-8, 8), (8, -8)]:
            actual = img.getpixel((x + dx, y + dy))
            if any(abs(a - b) > 8 for a, b in zip(actual, color)):
                return False
        return True

    command(f'mkdir -m 700 {path} && export HARMOSAIL_PIP_TEST={token} && echo created', '^created$')
    marker = 'harmosail-pip-close-' + token
    try:
        command('echo '+marker+' >/dev/kmsg && echo marked', '^marked$')
        for index, (r, g, b) in enumerate(colors):
            name = f'{path}/frame{index}'
            write_guest_file(gzip.compress(bytes([b, g, r, 255]) * (640*480)), name + '.gz')
            command('gzip -d ' + name + '.gz && echo frame-ready', '^frame-ready$')
        # Finite lifetime even if the phone disconnects during the test.
        script = f'cd {path} || exit 1\nfor i in $(seq 1 60); do cat frame0 >/dev/fb0; sleep 1; cat frame1 >/dev/fb0; sleep 1; done\n'
        write_guest_file(script.encode(), path + '/animate')
        command(f'sh {path}/animate >/dev/null 2>&1 & echo $! >{path}/pid; echo animation-started',
                '^animation-started$')
        click('uml-display-toggle')
        click('uml-pip')
        deadline = time.monotonic() + 15
        while not pip_window_open():
            if time.monotonic() > deadline:
                raise RuntimeError('the platform did not open a PiP window')
            time.sleep(.3)
        shell('uitest uiInput keyEvent Home')
        point = None
        states = []
        deadline = time.monotonic() + 25
        while time.monotonic() < deadline and len(states) < 3:
            if mission() != 'BACKGROUND' or shell('pidof ' + bundle) != pid:
                time.sleep(.3)
                continue
            if 'success: snapshot' not in shell('snapshot_display -f ' + remote):
                continue
            capture = dest/'pip-sample.jpeg'
            subprocess.run([*hdc, 'file', 'recv', remote, str(capture)], check=True, timeout=30)
            with Image.open(capture) as picture:
                img = picture.convert('RGB')
                if point is None:
                    point = next(((x, y) for y in range(16, img.height-16, 24)
                                  for x in range(16, img.width-16, 24)
                                  if any(solid_at(img, x, y, c) for c in colors)), None)
                if point:
                    for index, color in enumerate(colors):
                        if solid_at(img, *point, color) and (not states or states[-1] != index):
                            states.append(index)
            time.sleep(.17)
        if len(states) < 3:
            raise RuntimeError(f'Expected alternating guest pixels over the launcher, observed {states}')
        close_from_launcher()
        deadline = time.monotonic() + 10
        while pip_window_open():
            if time.monotonic() >= deadline:
                raise RuntimeError('system PiP window remained after pressing close')
            time.sleep(.3)
        if mission() != 'BACKGROUND':
            raise RuntimeError('closing PiP brought the app to the foreground')
        time.sleep(8)  # Closing PiP must leave the guest runnable.
    finally:
        shell('rm -f '+remote)
        shell('aa start -b '+bundle+' -a EntryAbility')
        nodes = wait(lambda n: 'uml-display-toggle' in n, 'return from PiP', 60)
        if 'uml-display' in nodes:
            click('uml-display-toggle')
        command(f'if test -s {path}/pid; then read animation_pid <{path}/pid; kill $animation_pid 2>/dev/null; fi; '
                f'rm -rf {path}; echo pip-cleaned', '^pip-cleaned$')
    deadline = time.monotonic() + 10
    while pip_window_open():
        if time.monotonic() >= deadline:
            raise RuntimeError('the system PiP window did not close')
        time.sleep(.3)
    power_log = command('dmesg | tail -120; echo pip-log-end', '^pip-log-end$')
    _, found, events = power_log.partition(marker)
    if not found or 'PM: suspend entry' in events:
        raise RuntimeError('guest was actively suspended after PiP closed')
    command('echo $HARMOSAIL_PIP_TEST', '^' + token + '$')
    if shell('pidof '+bundle) != pid:
        raise RuntimeError('HarmonyOS replaced the application during PiP')
    return dict(expected_rgb=colors, observed_frames=states, sample_xy=point,
                mission='BACKGROUND', same_process_after_restore=True, same_guest_shell=True, window_closed=True, suspended_after_close=False)
