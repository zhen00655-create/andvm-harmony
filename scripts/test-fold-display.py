#!/usr/bin/env python3
"""Verify that a physical fold changes the running KDE scanout and keeps the session."""
import argparse
import json
from pathlib import Path
import re
import secrets
import subprocess
import time

from uml_device_ui import controls, position

BUNDLE = 'cn.garychang.harmonsail'


def dimensions(node):
    x, y, right, bottom = map(int, re.findall(r'-?\d+', node['bounds']))
    return right - x, bottom - y


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', required=True)
    parser.add_argument('--posture-timeout', type=int, default=300, help='seconds to wait for each physical posture')
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    report = args.output / 'fold-display.json'
    if report.exists():
        parser.error('choose a new report directory')
    remote = '/data/local/tmp/harmosail-fit-' + secrets.token_hex(8) + '.json'

    def shell(command):
        return subprocess.check_output(['hdc', '-t', args.target, 'shell', command],
                                       text=True, timeout=25).strip()

    def read_nodes():
        if 'saved to' not in shell(f'uitest dumpLayout -b {BUNDLE} -p {remote}'):
            return {}
        return controls(json.loads(shell('cat ' + remote)))

    def mode_events(pid):
        log = shell(f'hilog -x -T HarmoSail -P {pid}')
        return [line for line in log.splitlines() if re.search(r'Desktop (requested|framebuffer) \d+ x \d+', line)]

    def sample(expected):
        display = shell('hidumper -s DisplayManagerService -a "-a"')
        state = re.search(r'(?m)^PhysicalFoldStatus:\s*(\w+)', display)
        if not state or state[1] != expected:
            return None
        nodes = read_nodes()
        if 'desktop-waiting' in nodes or 'desktop-image' not in nodes or 'desktop-shortcuts' in nodes:
            return None
        viewport = dimensions(nodes['uml-display'])
        image = dimensions(nodes['desktop-image'])
        pid = shell('pidof ' + BUNDLE)
        if not pid.isdecimal():
            return None
        log = '\n'.join(mode_events(pid))
        requested = re.findall(r'Desktop requested (\d+) x (\d+)', log)
        actual = re.findall(r'Desktop framebuffer (\d+) x (\d+)', log)
        if not requested or not actual or requested[-1] != actual[-1]:
            return None
        mode = tuple(map(int, actual[-1]))
        if min(viewport) <= 0 or any(i < .98 * v for i, v in zip(image, viewport)):
            return None
        if abs(mode[0] * viewport[1] / (mode[1] * viewport[0]) - 1) > .02:
            return None
        return dict(posture=expected, viewport=viewport, image=image, mode=mode,
                    presentation=nodes['desktop-image'].get('description', ''), pid=pid)

    def wait(expected):
        deadline = time.monotonic() + args.posture_timeout
        while time.monotonic() < deadline:
            try:
                result = sample(expected)
            except (subprocess.SubprocessError, json.JSONDecodeError):
                result = None
            if result:
                return result
            time.sleep(1)
        raise TimeoutError(f'No matching KDE mode on {expected} screen')

    def keyboard_cycle(screen):
        latest = mode_events(screen['pid'])[-1]
        heights = []
        for opening in (True, False):
            nodes = read_nodes()
            if ('desktop-shortcuts' in nodes) == opening:
                raise RuntimeError('Start the test with the soft keyboard closed')
            shell('uitest uiInput click ' + position(nodes['desktop-keyboard']))
            deadline = time.monotonic() + 25
            while time.monotonic() < deadline:
                nodes = read_nodes()
                if 'uml-display' not in nodes:
                    continue
                _, height = dimensions(nodes['uml-display'])
                resized = height < screen['viewport'][1] - 80 if opening else abs(height - screen['viewport'][1]) <= 2
                if ('desktop-shortcuts' in nodes) == opening and resized:
                    break
                time.sleep(.3)
            else:
                raise TimeoutError('Keyboard did not reach the expected layout')
            # Outlast the debounced mode request and any queued frame.
            time.sleep(1)
            if latest != mode_events(screen['pid'])[-1]:
                raise RuntimeError('Toggling the host keyboard changed the virtual monitor')
            heights.append(height)
        screen['keyboard_open_height'], screen['keyboard_closed_height'] = heights

    try:
        print('Fully open the phone and keep KDE in the foreground.', flush=True)
        inner = wait('EXPAND')
        keyboard_cycle(inner)
        (args.output / 'inner.json').write_text(json.dumps(inner, indent=2) + '\n')
        print('Inner KDE scanout verified. Close the phone fully and keep it unlocked.', flush=True)
        outer = wait('FOLDED')
        keyboard_cycle(outer)
        if inner['pid'] != outer['pid'] or inner['mode'] == outer['mode']:
            raise RuntimeError('Session restarted or scanout mode did not change')
        report.write_text(json.dumps(dict(inner=inner, outer=outer), indent=2) + '\n')
        print(report)
    finally:
        shell('rm -f ' + remote)


if __name__ == '__main__':
    main()
