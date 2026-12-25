"""Verify the live session statistics against work performed in the Debian guest."""
import base64
import re
import secrets

from uml_device_ui import position
from uml_display_test import capture_colors


def verify_statistics(command, wait, shell, hdc, dest, nonce):
    directory = '/tmp/harmosail-statistics-' + nonce
    fields = re.compile(r'vCPU (\d+)%\s+来宾画面更新 ([\d.]+) 次/秒\s+界面提交 ([\d.]+) 帧/秒')

    def guest(script, marker):
        encoded = base64.b64encode((script+'\n').encode()).decode()
        return command('echo '+encoded+' | base64 -d | sh', '^'+marker+'$')

    def click(key):
        nodes = wait(lambda n: key in n, key)
        shell('uitest uiInput click ' + position(nodes[key]))

    def sample(label, acceptable, seconds=50):
        def matches(nodes):
            text = nodes.get('uml-statistics', {}).get('text', '')
            result = fields.fullmatch(text)
            return result and acceptable(*map(float, result.groups()))
        reading = wait(matches, label, seconds)['uml-statistics']['text']
        print(label, reading, flush=True)
        return reading

    def toggle_statistics(label):
        click('uml-memory')
        click(label)

    color = [secrets.randbelow(96)+90, secrets.randbelow(64)+22, secrets.randbelow(64)+175]
    r, g, b = color
    remote = '/data/local/tmp/harmosail-statistics-'+nonce+'.jpeg'
    guest(f'set -e; mkdir {directory}; cd {directory}; '
          'test "$(cat /sys/class/graphics/fb0/virtual_size)" = 640,480; '
          'test "$(cat /sys/class/graphics/fb0/bits_per_pixel)" = 32; '
          'dd if=/dev/zero of=dark bs=1228800 count=1 status=none; '
          f"""perl -e 'print pack("C4",{b},{g},{r},255) x (640*480)' >color; """
          'test "$(wc -c <color)" = 1228800; echo frames-ready', 'frames-ready')
    showing_display = False
    showing_statistics = False
    try:
        toggle_statistics('显示运行统计')
        showing_statistics = True
        idle = sample('idle vCPU and untouched display', lambda cpu, gpu, ui: cpu < 45 and ui == 0, 90)
        guest('timeout 18 yes >/dev/null & echo load-started', 'load-started')
        busy = sample('busy vCPU', lambda cpu, gpu, ui: cpu >= 80)
        guest(f'cd {directory} && (set -e; for n in $(seq 1 40); do cat dark >/dev/fb0; sleep .2; '
              'cat color >/dev/fb0; sleep .2; done; echo done >finished) & echo frames-started', 'frames-started')
        click('uml-display-toggle')
        showing_display = True
        changing = sample('changing scanout and submitted ArkUI frames', lambda cpu, gpu, ui: gpu > 0 and ui > 0)
        click('uml-display-toggle')
        showing_display = False
        guest(f'cd {directory} && for n in $(seq 1 35); do test -f finished && break; sleep 1; done; '
              'test -f finished && echo animation-complete', 'animation-complete')
        click('uml-display-toggle')
        showing_display = True
        # The console driver may continue refreshing a stationary picture.
        # Check the pixels themselves and separately measure a guest with no new output.
        final_frame = sample('final framebuffer', lambda cpu, gpu, ui: True)
        nodes = wait(lambda n: 'uml-display' in n, 'guest display')
        evidence, _, _, _ = capture_colors(nodes, [color, color], shell, hdc, dest/'statistics-display.jpeg', remote)
        click('uml-display-toggle')
        showing_display = False
        # Suspend asynchronously so the shell can acknowledge the request before tasks freeze.
        guest('(sleep 2; echo mem >/sys/power/state) & echo suspending-guest', 'suspending-guest')
        try:
            wait(lambda n: 'uml-wake' in n, 'guest deep suspend', 40)
            suspended = sample('quiescent guest', lambda cpu, gpu, ui: cpu < 2 and gpu == 0 and ui == 0)
        finally:
            click('uml-wake')
        wait(lambda n: n.get('uml-command', {}).get('enabled') == 'true', 'woken guest')
        command('hello', r'^Hello, world!$')
        return dict(idle=idle, busy=busy, changing=changing, final_frame=final_frame,
                    suspended=suspended, display=evidence)
    finally:
        shell('rm -f '+remote)
        if showing_display:
            click('uml-display-toggle')
        if showing_statistics:
            toggle_statistics('隐藏运行统计')
        guest(f'rm -r {directory} && echo samples-cleaned', 'samples-cleaned')


def install_graphics_probe(command, name, fixture):
    import gzip
    import hashlib
    probe = fixture.read_bytes()
    digest = hashlib.sha256(probe).hexdigest()
    packed = gzip.compress(probe)
    for off in range(0, len(packed), 1300):
        encoded = base64.b64encode(packed[off:off+1300]).decode()
        command(f'echo {encoded} | base64 -d >>{name}/probe.gz && echo wrote-{off}', f'^wrote-{off}$')
    command(f'cd {name} && gzip -dc probe.gz >probe && chmod +x probe && sha256sum probe', '^'+digest+'  probe$')
    return digest


def verify_graphics_memory(command, wait, shell, directory, fixture):
    name = str(directory)
    visible = False
    started = []

    def click(key):
        nodes = wait(lambda n: key in n, key)
        shell('uitest uiInput click ' + position(nodes[key]))

    def reading(check):
        fmt = re.compile(r'图形资源\s+2D ([\d.]+)/64 MiB\s+Virgl ([\d.]+)/256 MiB\s+'
                         r'Venus 共享区 ([\d.]+)/128 MiB\s+内存不足 (\d+) 次')
        def extract(nodes):
            match = fmt.fullmatch(nodes.get('uml-graphics-memory', {}).get('text', ''))
            return tuple(map(float, match.groups())) if match else None
        nodes = wait(lambda n: (sample := extract(n)) and check(sample), 'graphics resource accounting', 45)
        print(nodes['uml-graphics-memory']['text'], flush=True)
        return extract(nodes)

    command('mkdir '+name+' && echo probe-directory', r'^probe-directory$')
    try:
        digest = install_graphics_probe(command, name, fixture)
        click('uml-memory')
        click('显示运行统计')
        visible = True
        baseline = reading(lambda _: True)
        def launch(slot):
            text = command(f'{name}/probe {name}/release-{slot} >{name}/log-{slot} 2>&1 & '
                           f'p{slot}=$!; echo owner-{slot}-$p{slot}', rf'^owner-{slot}-(\d+)$')
            started.append(slot)
            pid = int(re.search(rf'^owner-{slot}-(\d+)$', text, re.M)[1])
            command(f'for n in 1 2 3 4 5; do grep -qx resources-held {name}/log-{slot} && break; sleep 1; done; '
                    f'cat {name}/log-{slot}', r'^resources-held$')
            return pid

        def owners(present, absent):
            def matches(nodes):
                text = nodes.get('uml-virgl-holders', {}).get('text', '')
                return all(re.search(rf'probe \(PID {pid}\)\s+262144 B(?:\s|$)', text) for pid in present) and all(
                    f'(PID {pid})' not in text for pid in absent)
            return wait(matches, 'Virgl texture owners by guest PID', 45).get('uml-virgl-holders', {}).get('text', '')

        first, second = launch(1), launch(2)
        if first == second:
            raise RuntimeError('Two live probe processes reported the same PID')
        held = owners([first, second], [])
        charged = reading(lambda s: s[0] == baseline[0] and s[1] == baseline[1]+2 and
                          s[2] == baseline[2]+2 and s[3] == baseline[3]+2)
        command(f'touch {name}/release-1 && echo released-first', r'^released-first$')
        partial = owners([second], [first])
        reading(lambda s: s[1] == baseline[1]+1 and s[2] == baseline[2]+1)
        command(f'touch {name}/release-2 && echo released-second', r'^released-second$')
        restored = reading(lambda s: s[:3] == baseline[:3] and s[3] == charged[3])
        owners([], [first, second])
        return dict(columns=['2D MiB','Virgl MiB','Venus shared MiB','allocation refusals'],
                    baseline=baseline, held=charged, released=restored, probe_sha256=digest,
                    guest_pids=[first, second], holder_rows=held, after_first_release=partial)
    finally:
        for slot in started:
            command(f'touch {name}/release-{slot}; wait $p{slot}; echo probe-finished', r'^probe-finished$', 100)
        if visible:
            click('uml-memory')
            click('隐藏运行统计')
        command(f'cd / && rm -r {name} && echo probe-cleaned', r'^probe-cleaned$')


def verify_venus_memory(command, wait, shell, directory, fixture):
    """Read the renderer's allocation delta while the same guest PID stays alive."""
    def click(key):
        nodes = wait(lambda n: key in n, key)
        shell('uitest uiInput click ' + position(nodes[key]))

    def amount(nodes, pid):
        text = nodes.get('uml-venus-holders', {}).get('text', '')
        row = re.search(rf'probe \(PID {pid}\)\s+(\d+) B(?:\s|$)', text)
        return int(row[1]) if row else 0

    def run_script(script, pattern, seconds=45):
        # Source in the interactive shell so its background PID remains available.
        encoded = base64.b64encode(script.encode()).decode()
        return command(f'echo {encoded} | base64 -d >check.sh && . ./check.sh', pattern, seconds)

    def log_until(marker):
        # A live process waits for a sentinel after each operation. Surface a
        # failing driver or a missing package as soon as the process exits.
        script = (f'for n in $(seq 1 100); do grep -q "^{marker}" result && break; '
                  'kill -0 $vpid 2>/dev/null || break; sleep 1; done; cat result; echo log-read')
        text = run_script(script, r'^log-read$', 125)
        if not re.search('^'+marker, text, re.M):
            raise RuntimeError('Venus probe failed: '+text[-1200:])
        return text

    started = visible = False
    command('mkdir '+directory+' && echo probe-directory', r'^probe-directory$')
    try:
        digest = install_graphics_probe(command, directory, fixture)
        click('uml-memory')
        click('显示运行统计')
        visible = True
        run = run_script('for icd in /usr/share/vulkan/icd.d/virtio_icd*.json; do test -f "$icd" && break; done; '
                      'VK_DRIVER_FILES="$icd" VK_ICD_FILENAMES="$icd" ./probe >result 2>&1 & vpid=$!; echo owner-$vpid',
                      r'^owner-(\d+)$')
        started = True
        pid = int(re.search(r'^owner-(\d+)$', run, re.M)[1])
        ready = log_until(f'ready pid={pid}$')
        device = re.search(r'^device=(.*Venus.*)$', ready, re.M)[1]
        baseline = amount(wait(lambda n: 'uml-statistics' in n, 'live GPU statistics'), pid)
        command('touch allocate && echo allocating', r'^allocating$')
        log_until('held=16777216$')
        held = wait(lambda n: amount(n, pid) == baseline + 16777216, 'Vulkan allocation by guest PID', 45)
        command('touch release && echo releasing', r'^releasing$')
        log_until('freed$')
        restored = wait(lambda n: 'uml-statistics' in n and amount(n, pid) == baseline, 'Vulkan free by guest PID', 45)
        command('kill -0 $vpid && touch finish && wait $vpid && echo exited', r'^exited$')
        started = False
        return dict(device=device, guest_pid=pid, baseline_bytes=baseline, held_bytes=amount(held, pid),
                    freed_bytes=amount(restored, pid), probe_sha256=digest,
                    holder_rows=held['uml-venus-holders']['text'])
    finally:
        if started:
            command('touch allocate release finish; wait $vpid; echo probe-finished', r'^probe-finished$', 120)
        if visible:
            click('uml-memory')
            click('隐藏运行统计')
        command(f'cd / && rm -r {directory} && echo probe-cleaned', r'^probe-cleaned$')
