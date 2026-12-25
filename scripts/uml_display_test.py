"""Compare pixels written by the guest with the physical display capture."""
import base64
import struct
import gzip
import re
import secrets
import subprocess
import time

from uml_device_ui import position


def capture_colors(nodes, colors, shell, hdc, path, remote):
    from PIL import Image
    l, t, r, b = map(int, re.findall(r'-?\d+', nodes['uml-display']['bounds']))
    x, y = (l+r)//2, (t+b)//2
    quarter = int(min((r-l)*0.75, b-t)/4)
    evidence = None
    for _ in range(8):
        if 'success: snapshot' not in shell('snapshot_display -f '+remote):
            continue
        subprocess.run([*hdc,'file','recv',remote,str(path)],check=True,timeout=30)
        with Image.open(path) as picture:
            samples = [picture.getpixel((x, y-quarter)), picture.getpixel((x, y+quarter))]
        if all(abs(observed-expected) <= 12 for s,c in zip(samples, colors) for observed,expected in zip(s,c)):
            evidence = dict(size=[640,480], expected_rgb=colors, screenshot_rgb=samples)
            break
        time.sleep(.4)
    if evidence is None:
        raise RuntimeError(f'Guest RGB {colors} did not reach the display')
    return evidence, x, y, quarter


def verify_blob(command, write_guest_file, shell, wait, hdc, dest, nonce, fixture):
    color = (40 + secrets.randbelow(70), 135 + secrets.randbelow(90), 70 + secrets.randbelow(60))
    rgb = bytes(color).hex()
    path = f'/tmp/harmosail-blob-{nonce}'
    write_guest_file(fixture, path+'.gz')
    command(f'gzip -dc {path}.gz >{path} && chmod +x {path} && echo blob-ready', r'^blob-ready$')
    command(f'HARMOSAIL_HOLD_SCANOUT=1 {path} --blob {rgb} >{path}.log 2>&1 & bp=$!; echo started-$bp',
            r'^started-[0-9]+$')
    remote = f'/data/local/tmp/harmosail-blob-{nonce}.jpeg'
    showing = False
    try:
        reply = command(f'for i in $(seq 1 25); do grep -q "^DRM Virgl2 blob frame" {path}.log && break; '
                        f'sleep 1; done; cat {path}.log', '^DRM Virgl2 blob frame #' + rgb + '$', 40)
        (dest/'blob-console.txt').write_text(reply)
        nodes = wait(lambda n: 'uml-display-toggle' in n, 'display toggle')
        shell('uitest uiInput click ' + position(nodes['uml-display-toggle']))
        showing = True
        nodes = wait(lambda n: 'uml-display' in n, 'guest blob scanout')
        evidence, _, _, _ = capture_colors(nodes, [color, color], shell, hdc, dest/'blob.jpeg', remote)
        return evidence
    finally:
        shell('rm -f '+remote)
        if showing:
            nodes = wait(lambda n: 'uml-display-toggle' in n, 'return to terminal')
            shell('uitest uiInput click ' + position(nodes['uml-display-toggle']))
            wait(lambda n: 'uml-console' in n, 'guest terminal')
        command(f'kill "$bp" 2>/dev/null; wait "$bp" 2>/dev/null; rm -f {path} {path}.gz {path}.log; '
                'echo blob-closed', r'^blob-closed$')


def verify_display(command, write_guest_file, shell, wait, hdc, dest, nonce, touch):
    geometry = command('cat /sys/class/graphics/fb0/virtual_size /sys/class/graphics/fb0/bits_per_pixel',
                       r'^640,480\n32$')
    (dest/'framebuffer.txt').write_text(geometry)
    # Change both bands on every run to exclude cached frames.
    colors = [(180 + secrets.randbelow(65), 30 + secrets.randbelow(70), 20 + secrets.randbelow(50)),
              (20 + secrets.randbelow(50), 120 + secrets.randbelow(80), 175 + secrets.randbelow(70))]
    pixels = b''.join(bytes((b, g, r, 255)) * (640*240) for r, g, b in colors)
    path = f'/tmp/harmosail-display-{nonce}.gz'
    write_guest_file(gzip.compress(pixels), path)
    command(f'gzip -dc {path} >/dev/fb0 && rm {path} && echo frame-written', r'^frame-written$')
    if touch:
        events = f'/tmp/harmosail-touch-{nonce}'
        command('for e in /sys/class/input/event*; do read n <"$e/device/name"; '
                'if [ "$n" = "Kernarium Touchscreen" ]; then ev=/dev/input/${e##*/}; break; fi; done; '
                f'test -c "$ev" && {{ cat "$ev" >{events} & ep=$!; echo capturing; }}', r'^capturing$')
    toggle = 'uml-display-toggle'
    remote = f'/data/local/tmp/harmosail-gpu-{nonce}.jpeg'
    showing_display = False
    try:
        nodes = wait(lambda n: toggle in n, 'display toggle')
        shell('uitest uiInput click ' + position(nodes[toggle]))
        showing_display = True
        nodes = wait(lambda n: 'uml-display' in n, 'guest scanout')
        evidence, x, y, quarter = capture_colors(nodes, colors, shell, hdc, dest/'display.jpeg', remote)
        if touch:
            # evdev suppresses unchanged absolute axes across contacts. Move
            # both axes away from the probe point before checking its report.
            shell(f'uitest uiInput click {x+quarter} {y+quarter}')
            shell(f'uitest uiInput click {x} {y-quarter}')
            time.sleep(.4)
    finally:
        shell('rm -f '+remote)
        if showing_display:
            nodes = wait(lambda n: toggle in n, 'return to terminal')
            shell('uitest uiInput click '+position(nodes[toggle]))
            wait(lambda n: 'uml-console' in n, 'guest terminal')
        if touch:
            # Reap the reader even when screenshot comparison fails. wait keeps
            # an interactive shell's job notification out of the base64 record.
            reply = command(f'kill "$ep"; wait "$ep" 2>/dev/null; printf "EVENTS:"; '
                            f'base64 -w 0 {events}; echo; rm -f {events}', r'^EVENTS:[A-Za-z0-9+/=]*$')

    if touch:
        if not re.search(r'^EVENTS:[A-Za-z0-9+/=]+$', reply, re.M):
            raise RuntimeError('No Linux touch event after the physical tap')
        raw = base64.b64decode(re.search(r'^EVENTS:([A-Za-z0-9+/=]+)$', reply, re.M)[1])
        records = list(struct.iter_unpack('<qqHHi', raw))
        evdev = [(kind, code, value) for _, _, kind, code, value in records]
        for code, expected in [(53, 16384), (54, 8192)]:
            if not any(t == 3 and c == code and abs(v-expected) < 400 for t,c,v in evdev):
                raise RuntimeError(f'Unexpected Linux touch position: {evdev}')
        ids = [v for t,c,v in evdev if t == 3 and c == 57]
        if not ids or ids[0] < 0 or ids[-1] != -1 or (0,0,0) not in evdev:
            raise RuntimeError(f'Missing contact press/release: {evdev}')
        evidence['evdev'] = evdev
    return evidence


def verify_hid(command, shell, wait, nonce, device):
    mouse = device == 'Mouse'
    path = f'/tmp/harmosail-{device}-{nonce}'
    command('ev=""; for e in /sys/class/input/event*; do read n <"$e/device/name"; '
            f'if [ "$n" = "Kernarium {device}" ]; then ev=/dev/input/${{e##*/}}; break; fi; done; '
            f'test -c "$ev" && {{ cat "$ev" >{path} & kp=$!; echo key-capture; }}', r'^key-capture$')
    toggle = 'uml-display-toggle'
    displayed = False
    try:
        nodes = wait(lambda n: toggle in n, 'display toggle')
        shell('uitest uiInput click '+position(nodes[toggle]))
        displayed = True
        nodes = wait(lambda n: 'uml-display' in n, 'guest keyboard focus')
        shell('uitest uiInput click '+position(nodes['uml-display']))
        if mouse:
            x, y = map(int, position(nodes['uml-display']).split())
            shell(f'uinput -M -m {x-40} {y-40} {x} {y} 300')
            shell(f'uinput -M -m {x+40} {y+24} {x} {y} 300 -c 0 -s 1')
        else:
            shell('uitest uiInput keyEvent 2017')  # Harmony KEYCODE_A
        time.sleep(.5)
    finally:
        if displayed:
            nodes = wait(lambda n: toggle in n, 'return from keyboard test')
            shell('uitest uiInput click '+position(nodes[toggle]))
            wait(lambda n: 'uml-console' in n, 'guest terminal')
        reply = command(f'kill "$kp"; wait "$kp" 2>/dev/null; printf "KEYS:"; base64 -w 0 {path}; '
                        f'echo; rm -f {path}', r'^KEYS:[A-Za-z0-9+/=]*$')
    raw = base64.b64decode(re.search(r'^KEYS:([A-Za-z0-9+/=]*)$', reply, re.M)[1], validate=True)
    events = [(kind, code, value) for _, _, kind, code, value in struct.iter_unpack('<qqHHi', raw)]
    code = 272 if mouse else 30  # BTN_LEFT or KEY_A
    if [value for kind, key, value in events if kind == 1 and key == code] != [1, 0]:
        raise RuntimeError(f'Linux {device} press and release missing: {events}')
    if mouse:
        axes = {axis for kind, axis, value in events if kind == 2 and value != 0}
        if not ({0, 1} & axes) or 8 not in axes:
            raise RuntimeError(f'Linux mouse motion or wheel missing: {events}')
    return events


def verify_plasma(command, shell, wait, hdc, dest, nonce):
    from PIL import Image, ImageChops

    command('id -un', r'^debian$')
    command('dpkg --print-architecture', r'^arm64$')
    # Poll inside the guest so the initial login, KWin and shell can start
    # independently. Process names alone do not establish a visible desktop.
    session = command('for i in $(seq 1 240); do pgrep -x plasmashell >/dev/null && break; sleep 3; done; '
                      'pgrep -ax kwin_wayland; pgrep -ax plasmashell; ls -l /run/user/1000/wayland-*; echo session-checked',
                      r'^session-checked$', seconds=780)
    (dest/'wayland.txt').write_text(session)
    kwin = re.search(r'^(\d+) /usr/bin/kwin_wayland\b', session, re.M)
    plasma = re.search(r'^(\d+) /usr/bin/plasmashell\b', session, re.M)
    if not kwin or not plasma or not re.search(r'^s[^\n]+/wayland-\d+$', session, re.M):
        raise RuntimeError('Incomplete Wayland session: ' + session[-1200:])

    toggle = 'uml-display-toggle'
    remote = f'/data/local/tmp/harmosail-plasma-{nonce}.jpeg'
    nodes = wait(lambda n: toggle in n, 'display toggle')
    shell('uitest uiInput click ' + position(nodes[toggle]))
    try:
        nodes = wait(lambda n: 'uml-display' in n, 'desktop view')
        left, top, right, bottom = map(int, re.findall(r'-?\d+', nodes['uml-display']['bounds']))
        width = min(right - left, (bottom - top) * 4 // 3)
        height = width * 3 // 4
        x = (left + right - width) // 2
        y = (top + bottom - height) // 2

        def capture(name):
            if 'success: snapshot' not in shell('snapshot_display -f '+remote):
                raise RuntimeError('Could not capture the physical display')
            photo = dest / (name + '.jpeg')
            subprocess.run([*hdc, 'file', 'recv', remote, str(photo)], check=True, timeout=30,
                           stdout=subprocess.DEVNULL)
            with Image.open(photo) as screen:
                return screen.crop((x, y, x + width, y + height)).convert('RGB')

        deadline = time.monotonic() + 900
        while time.monotonic() < deadline:
            desktop = capture('desktop')
            sample = desktop.resize((64, 48), Image.Resampling.NEAREST)
            # Require color above the panel as well as a rendered bottom panel.
            wallpaper = sample.crop((0, 0, 64, 40))
            if len(set(wallpaper.getdata())) > 160 and max(sample.getpixel((29, 46))) > 120:
                break
            time.sleep(3)
        else:
            raise RuntimeError('No KDE wallpaper and panel in the phone viewport')
        desktop.save(dest/'desktop-crop.png')
        shell(f'uinput -T -c {x + width * 30 // 640} {y + height * 462 // 480}')
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            menu = capture('launcher')
            delta = ImageChops.difference(desktop, menu).convert('L').resize((80, 60))
            changed = sum(value > 24 for value in delta.getdata())
            if changed > 550:
                menu.save(dest/'launcher-crop.png')
                return dict(kwin_pid=int(kwin[1]), plasmashell_pid=int(plasma[1]),
                            launcher_changed_samples=changed, sampled_pixels=4800)
            time.sleep(2)
        raise RuntimeError('Touch did not open the application launcher')
    finally:
        shell('rm -f '+remote)
        nodes = wait(lambda n: toggle in n, 'return to serial console')
        shell('uitest uiInput click ' + position(nodes[toggle]))
