#!/usr/bin/env python3
"""Install a signed HAP, boot the selected Debian disk and verify a real apt install after a cold restart."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import re
import secrets
import shlex
import subprocess
import time
from uml_device_ui import console_delta, controls, position

BUNDLE = 'cn.garychang.harmonsail'
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--target', required=True)
parser.add_argument('--hap', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
parser.add_argument('--package', choices=('hello', 'vulkan-tools', 'chromium'), default='hello',
                    help='run hello, check the Chromium version, or enumerate the Vulkan device')
parser.add_argument('--cpu-settings', action='store_true',
                    help='select one and two CPUs in ArkUI, verify each cold boot and restore the previous setting')
parser.add_argument('--docker', action='store_true',
                    help='install Debian Docker and verify container networking and a named volume across a cold HAP restart')
parser.add_argument('--dual-cpu', action='store_true',
                    help='verify two online Linux CPUs and run one Debian process on each after reboot')
parser.add_argument('--apt-mirror', default='https://deb.debian.org/debian')
parser.add_argument('--graphics-memory', type=Path, metavar='ARM64_ELF',
                    help='verify Virgl and Venus allocations, refusal and release using the Actions DRM fixture')
parser.add_argument('--venus-memory', type=Path, metavar='ARM64_ELF',
                    help='verify device-only Vulkan memory against a live Debian Venus process')
parser.add_argument('--terminal-keys', action='store_true', help='verify terminal keys through the phone UI and guest TTY')
parser.add_argument('--statistics', action='store_true',
                    help='measure idle and loaded vCPU time and verify live framebuffer statistics')
parser.add_argument('--start-space', action='store_true',
                    help='exercise the debug HAP storage gate before starting Debian')
parser.add_argument('--background', action='store_true',
                    help='measure a one-minute background task using guest timestamps and Harmony ability state')
parser.add_argument('--runtime-space', action='store_true',
                    help='lower the debug storage reading on a running guest and verify Linux deep suspend and resume')
parser.add_argument('--use-installed-package', action='store_true',
                    help='verify the existing package before and after restart without an APT transaction')
restart_mode = parser.add_mutually_exclusive_group()
restart_mode.add_argument('--background-restart', action='store_true',
                          help='verify an installed package, disk state and the notice after killing the background HAP')
restart_mode.add_argument('--reboot-installed-package', action='store_true',
                    help='use guest systemctl reboot and verify an already installed package without network access')
restart_mode.add_argument('--upgrade-running-desktop', action='store_true',
                          help='install via APT in the open mobile Debian terminal, then update the HAP in place')
args = parser.parse_args()
download_required = not (args.use_installed_package or args.reboot_installed_package or args.background_restart)
if args.docker and not download_required:
    parser.error('--docker tests an application cold restart and installs packages')
if args.upgrade_running_desktop and (args.cpu_settings or args.start_space or args.runtime_space or
        args.docker or args.background or args.terminal_keys or args.statistics or args.venus_memory or args.graphics_memory):
    parser.error('desktop upgrade uses the mobile UI and a non-root account; use the developer HAP for these fixtures')
if not re.fullmatch(r'https://[a-zA-Z0-9.-]+/[a-zA-Z0-9_/.-]*', args.apt_mirror):
    parser.error('use an HTTPS repository base')
args.output.mkdir(exist_ok=True, parents=True)
hdc = ['hdc', '-t', args.target]
nonce = secrets.token_hex(8)
layout = '/data/local/tmp/harmosail-debian-' + nonce + '.json'
report = args.output/'report.json'
report.unlink(missing_ok=True)
transcript = ''


def shell(line):
    return subprocess.check_output([*hdc, 'shell', line], text=True, timeout=25).strip()


def wait(predicate, label, seconds=45):
    global transcript
    deadline = time.monotonic() + seconds
    next_wake = time.monotonic() + 45
    while time.monotonic() < deadline:
        # Keep the foreground guest running while dpkg unpacks on the phone.
        if (args.docker or args.upgrade_running_desktop) and seconds >= 480 and time.monotonic() >= next_wake:
            shell('power-shell wakeup')
            next_wake = time.monotonic() + 45
        try:
            if 'saved to' in shell(f'uitest dumpLayout -b {BUNDLE} -p {layout}'):
                nodes = controls(json.loads(shell('cat ' + layout)))
                transcript = nodes.get('uml-console', {}).get('text', '')
                if predicate(nodes):
                    return nodes
        except (json.JSONDecodeError, subprocess.TimeoutExpired):
            pass
        time.sleep(.3)
    raise RuntimeError(f'{label} timed out\n{transcript[-1600:]}')


def stage(line):
    print('Debian terminal input', repr(line), flush=True)
    nodes = wait(lambda n: 'uml-command' in n, 'input')
    shell('uitest uiInput inputText ' + position(nodes['uml-command']) + ' ' + shlex.quote(line))
    return wait(lambda n: n.get('uml-command', {}).get('text') == line, 'literal input')


def submit(line):
    nodes = stage(line)
    previous = transcript
    shell('uitest uiInput click ' + position(nodes['uml-send']))
    return previous


def command(line, pattern, seconds=45):
    if args.upgrade_running_desktop:
        # A VT screen can rewrite existing rows. Read the completed command's
        # own screen region so a redraw cannot replay an older APT receipt.
        marker = 'harmosail-cmd-' + secrets.token_hex(6)
        submit(f"echo {marker}; {line}")
        boundary = '\n' + marker + '\n'

        def mobile_result(_):
            _, found, body = ('\n' + transcript).rpartition(boundary)
            return found and re.search(pattern, body, re.M)

        wait(mobile_result, line, seconds)
        return ('\n' + transcript).rpartition(boundary)[2]
    previous = submit(line)
    output = ''

    def received(_):
        nonlocal previous, output
        if previous != transcript:
            output += console_delta(previous, transcript)
            previous = transcript
        return re.search(pattern, output.partition('\n')[2], re.M)

    wait(received, line, seconds)
    return output.partition('\n')[2]


def verify_terminal_keys():
    def click(key):
        nodes = wait(lambda n: key in n, key)
        shell('uitest uiInput click ' + position(nodes[key]))

    def press(label):
        click('uml-terminal-keys')
        click(label)

    labels = ('Tab 补全', '上一条命令 ↑', '下一条命令 ↓', 'Esc', 'Ctrl+D')
    raw = '78 79 09 1b 5b 41 1b 5b 42 1b 04 03'
    # A timeout restores the TTY even if the phone disconnects midway.
    reader = (f'm=$(stty -F /dev/tty -g); stty -F /dev/tty raw -echo min 1 time 0; echo listening-{nonce}; '
              f'timeout --foreground 180 dd if=/dev/tty bs=1 count={len(raw.split())} status=none | od -An -tx1; '
              'stty -F /dev/tty "$m"; echo keys-done')
    encoded = base64.b64encode(reader.encode()).decode()
    script = '/tmp/harmosail-key-reader-' + nonce
    command(f'echo {encoded} | base64 -d >{script}; sh {script}; rm -f {script}', '^listening-' + nonce + '$')
    stage('xy')
    for label in labels:
        press(label)
    stage('discard')
    click('uml-interrupt')
    def raw_keys_received(_):
        _, marker, reply = transcript.rpartition('listening-' + nonce + '\n')
        return marker and raw in reply and 'keys-done' in reply.splitlines()

    wait(raw_keys_received, 'guest raw key bytes', 100)

    path = '/tmp/harmosail-completion-' + nonce
    command(f'echo completed-{nonce} >{path} && echo file-ready', r'^file-ready$')
    try:
        stage('cat ' + path[:-3])
        press(labels[0])
        click('uml-send')
        wait(lambda _: 'completed-' + nonce in transcript.splitlines(), 'Bash filename completion')
        counter = path + '.count'
        command(f'echo entry >>{counter}; wc -l {counter}', '^1 ' + re.escape(counter) + '$')
        press(labels[1])
        click('uml-send')
        wait(lambda _: '2 ' + counter in transcript.splitlines(), 'Bash history recall')
    finally:
        command(f'rm -f {path} {path}.count && echo terminal-cleaned', r'^terminal-cleaned$')
    (args.output/'terminal-keys.txt').write_text(transcript)
    return dict(tty_bytes=raw, completion=True, history=True)


storage_fixture = 'data/storage/el2/base/haps/entry/cache/harmosail-test-free-space-mib'
owns_storage_fixture = False


def fixture_shell(line):
    return subprocess.check_output([*hdc, 'shell', '-b', BUNDLE, line], text=True, timeout=25).strip()


def cold_boot(check_space=False):
    global owns_storage_fixture
    previous = shell('pidof ' + BUNDLE)
    if 'successfully' not in shell('aa force-stop ' + BUNDLE):
        raise RuntimeError('could not stop the application')
    if check_space:
        if fixture_shell(f'set -C; echo 1535 > {storage_fixture} && echo ready') != 'ready':
            raise RuntimeError('could not exclusively create storage availability fixture')
        owns_storage_fixture = True
    options = ' --ps startSpaceTest on' if check_space else ''
    if 'successfully' not in shell(f'aa start -b {BUNDLE} -a EntryAbility'+options):
        raise RuntimeError('could not launch the application')
    if check_space:
        nodes = wait(lambda n: 'uml-storage-retry' in n, 'storage shortage notice')
        notice = nodes['uml-storage-notice']['text']
        if ('1.5 GiB' not in notice or '1535 MiB' not in notice or transcript or
                nodes['uml-command'].get('enabled') != 'false'):
            raise RuntimeError('unexpected state before guest startup: '+notice)
        (args.output/'storage-notice.txt').write_text(notice+'\n')
        held_process = shell('pidof '+BUNDLE)
        if fixture_shell(f'echo 1536 > {storage_fixture} && echo ready') != 'ready':
            raise RuntimeError('could not update the debug storage reading')
        shell('uitest uiInput click '+position(nodes['uml-storage-retry']))
    wait(lambda _: 'HarmoSail: starting /sbin/init on the imported GPT disk' in transcript and
         'root@debian:' in transcript, 'Debian serial login', 300)
    current = shell('pidof ' + BUNDLE)
    if not current.isdigit() or current == previous:
        raise RuntimeError('cold boot did not create a new application process')
    if check_space and current != held_process:
        raise RuntimeError('storage retry restarted the application')
    return current


def verify_runtime_space():
    def set_space(mib):
        if fixture_shell(f'echo {mib} > {storage_fixture} && echo ready') != 'ready':
            raise RuntimeError('could not change the debug storage reading')

    guest_id = boot_id()
    host_pid = shell('pidof ' + BUNDLE)
    path = '/root/.harmosail-space-' + nonce
    probe = command(f'HARMOSAIL_SPACE_TOKEN={nonce}; echo {nonce} > {path}; echo shell-pid=$$',
                    r'^shell-pid=\d+$')
    guest_pid = re.search(r'^shell-pid=(\d+)$', probe, re.M)[1]
    try:
        set_space(1024)
        time.sleep(6)
        command('echo boundary-running', '^boundary-running$')
        set_space(1023)
        nodes = wait(lambda n: 'uml-space-resume' in n, 'low-space deep suspend', 60)
        if 'uml-wake' in nodes or nodes['uml-command']['enabled'] != 'false':
            raise RuntimeError('storage pause allowed ordinary wake or console input')
        set_space(1535)
        shell('uitest uiInput click ' + position(nodes['uml-space-resume']))
        wait(lambda n: '仍不足' in n.get('uml-space-paused', {}).get('text', ''), 'refused early resume')
        set_space(1536)
        time.sleep(3)
        nodes = wait(lambda n: 'uml-space-resume' in n, 'waiting for explicit resume')
        shell('uitest uiInput click ' + position(nodes['uml-space-resume']))
        wait(lambda n: n.get('uml-command', {}).get('enabled') == 'true' and
             'uml-space-resume' not in n, 'Linux thaw')
        command('echo $HARMOSAIL_SPACE_TOKEN $$', f'^{nonce} {guest_pid}$')
        command('cat ' + path, '^' + nonce + '$')
        if boot_id() != guest_id or shell('pidof ' + BUNDLE) != host_pid:
            raise RuntimeError('guest or application restarted during storage pause')
        logs = command("dmesg | grep PM: | tail -8", r'PM: suspend exit')
        if 'PM: suspend entry (deep)' not in logs:
            raise RuntimeError('guest deep sleep entry missing')
        (args.output/'storage-suspend.txt').write_text(logs)
        if args.background:
            # While Linux is asleep for the background edge, lower the host
            # reading. Returning to the app must preserve the storage hold.
            try:
                shell('uitest uiInput keyEvent Home')
                time.sleep(10)
                set_space(1023)
            finally:
                shell(f'aa start -b {BUNDLE} -a EntryAbility')
            nodes = wait(lambda n: 'uml-space-resume' in n, 'low space retained on foreground return')
            if 'uml-wake' in nodes or nodes['uml-command']['enabled'] != 'false':
                raise RuntimeError('foreground bypassed the storage hold')
            set_space(1536)
            shell('uitest uiInput click ' + position(nodes['uml-space-resume']))
            wait(lambda n: n.get('uml-command', {}).get('enabled') == 'true', 'thaw after foreground hold')
            command('echo $HARMOSAIL_SPACE_TOKEN $$', f'^{nonce} {guest_pid}$')
        return dict(background_storage_hold=args.background, debug_space_mib=[1024, 1023, 1535, 1536], host_pid=host_pid,
                    guest_boot_id=guest_id, guest_shell_pid=guest_pid, retained_variable_and_file=True)
    finally:
        set_space(1536)
        nodes = wait(lambda n: 'uml-command' in n, 'console')
        if 'uml-space-resume' in nodes:
            shell('uitest uiInput click ' + position(nodes['uml-space-resume']))
            wait(lambda n: n.get('uml-command', {}).get('enabled') == 'true', 'cleanup after thaw')
        nodes = wait(lambda n: 'uml-interrupt' in n, 'cleanup input')
        if nodes.get('uml-command', {}).get('text'):
            shell('uitest uiInput click ' + position(nodes['uml-interrupt']))
        command(f'rm -f {path}; unset HARMOSAIL_SPACE_TOKEN; echo space-cleaned', '^space-cleaned$')


def install_package():
    work = '/tmp/harmosail-apt-' + nonce
    repo = work + '/sources.list'
    command(f'mkdir -m 755 {work} && mkdir {work}/archives {work}/lists && '
            f'echo deb {args.apt_mirror} trixie main >{repo} && cat {repo}', r'^deb https://')
    # Keep the selected mirror local to this shell session and preserve the
    # installed distribution's repository definitions and archive keyring.
    privilege = 'sudo -n ' if args.upgrade_running_desktop else ''
    apt = (f'{privilege}env LC_ALL=C apt-get -o Dir::Etc::sourcelist={repo} -o Dir::Etc::sourceparts=- '
           f'-o Dir::State::lists={work}/lists -o Dir::Cache::archives={work}/archives -o Acquire::Languages=none')
    try:
        update = command(apt + ' -o APT::Update::Error-Mode=any -q update; echo update-status=$?',
                         r'^update-status=\d+$', 1000)
        (args.output/'apt-update.txt').write_text(update)
        if not re.search(r'^update-status=0$', update, re.M):
            raise RuntimeError(update[-1200:])
        install = command(apt + f' -q -y --reinstall --no-install-recommends install {args.package}; echo install-status=$?',
                          r'^install-status=\d+$', 800)
        (args.output/'apt-install.txt').write_text(install)
        if not re.search(r'^install-status=0$', install, re.M):
            raise RuntimeError(install[-1200:])
        download = re.search(r'^Get:\d+ ' + re.escape(args.apt_mirror.rstrip('/')) +
                             r'/? trixie/main arm64 ' + re.escape(args.package) + r' arm64 (\S+) \[[^\]\n]+\]$', install, re.M)
        if not download:
            raise RuntimeError(f'APT did not report downloading the ARM64 {args.package} package from the selected mirror')
        if args.docker:
            log = work+'/engine.log'
            result = command('DEBIAN_FRONTEND=noninteractive '+apt+
                             f' -q -y --no-remove --no-install-recommends install docker.io docker-cli busybox-static iptables'
                             f' >{log} 2>&1; rc=$?; tail -18 {log}; echo engine-install=$rc', r'^engine-install=\d+$', 2400)
            (args.output/'docker-apt.txt').write_text(result)
            if 'engine-install=0' not in result.splitlines():
                raise RuntimeError('Debian Docker installation failed: '+result[-1400:])
        return download[0], download[1]
    finally:
        command(f'{privilege}rm -rf {work} && echo apt-cleaned', r'^apt-cleaned$')

def run_installed_package():
    if args.package == 'hello':
        output = command('hello', r'^Hello, world!$')
        return re.search(r'^Hello, world!$', output, re.M)[0]
    if args.package == 'chromium':
        pattern = r'^Chromium [^\n]+'
        return re.search(pattern, command('chromium --version', pattern), re.M)[0]
    summary = '/tmp/harmosail-vulkaninfo-' + nonce
    pattern = r'^\s*deviceName\s*=\s*(Virtio-GPU Venus[^\n]+)$'
    output = command(f'vulkaninfo --summary >{summary} 2>&1 && grep deviceName {summary}', pattern, 150)
    return re.search(pattern, output, re.M)[1].strip()


def verify_dual_cpu():
    command('cat /sys/devices/system/cpu/online', r'^0-1$')
    # Each awk process reads its own CPU number from procfs after taskset
    # has applied the mask. The two output files keep the result ordered.
    workload = """set -e
dir=$(mktemp -d)
trap 'rm -f "$dir/a" "$dir/b"; rmdir "$dir"' EXIT
taskset -c 0 awk '{print "cpu0-ran=" $39}' /proc/self/stat > "$dir/a" & a=$!
taskset -c 1 awk '{print "cpu1-ran=" $39}' /proc/self/stat > "$dir/b" & b=$!
wait "$a"
wait "$b"
cat "$dir/a" "$dir/b"
"""
    encoded = base64.b64encode(workload.encode()).decode()
    command('echo '+encoded+' | base64 -d | sh', r'^cpu0-ran=0\n+cpu1-ran=1$', 120)
    return dict(online='0-1', observed_cpus=[0, 1])


def verify_cpu_settings():
    values = {'CPU · 默认': '下次启动使用默认 CPU 数',
              'CPU · 1': '下次启动使用 1 个 CPU', 'CPU · 2': '下次启动使用 2 个 CPU'}
    button = 'uml-cpus'
    original = wait(lambda n: button in n, 'vCPU settings')[button]['text']
    if original not in values:
        raise RuntimeError('Unknown vCPU setting: '+original)

    def select(label):
        nodes = wait(lambda n: button in n, 'vCPU settings')
        shell('uitest uiInput click '+position(nodes[button]))
        choice = values[label]
        nodes = wait(lambda n: choice in n, choice)
        shell('uitest uiInput click '+position(nodes[choice]))
        wait(lambda n: n.get(button, {}).get('text') == label and choice not in n, label)

    boots = []
    try:
        for label, mask in [('CPU · 1', '0'), ('CPU · 2', '0-1')]:
            select(label)
            cold_boot()
            command('cat /sys/devices/system/cpu/online', '^'+mask+'$')
            boots.append(dict(setting=label, online=mask, boot_id=boot_id()))
        verify_dual_cpu()
    finally:
        if original != 'CPU · 2' or len(boots) != 2:
            select(original)
            cold_boot()
    if boots[0]['boot_id'] == boots[1]['boot_id']:
        raise RuntimeError('The vCPU setting did not take effect on a new boot')
    return boots


def boot_id():
    pattern = r'^[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}$'
    return re.search(pattern, command('cat /proc/sys/kernel/random/boot_id', pattern), re.M)[0]


def guest_reboot(old_pid):
    submit('systemctl reboot')
    wait(lambda _: 'root@debian:' in transcript and
         'HarmoSail: starting /sbin/init on the imported GPT disk' in transcript and
         shell('pidof ' + BUNDLE) not in ('', old_pid), 'guest-initiated reboot', 420)
    return shell('pidof ' + BUNDLE)


def install_hap():
    result = subprocess.check_output([*hdc, 'install', args.hap.resolve()], text=True, timeout=240)
    if 'install bundle successfully' not in result:
        raise RuntimeError(result)


def mobile_terminal():
    nodes = wait(lambda n: 'mobile-terminal' in n, 'mobile Linux session', 180)
    if 'uml-display' in nodes:
        shell('uitest uiInput click ' + position(nodes['mobile-terminal']))
    nodes = wait(lambda n: re.search(r'^debian@debian:[^\n]*\$ ', transcript, re.M)
                 and 'uml-command' in n, 'Debian desktop serial login', 480)
    if nodes['uml-command'].get('text'):
        raise RuntimeError('The terminal has a draft. Run on an idle mobile terminal.')
    pid = shell('pidof ' + BUNDLE)
    if not pid.isdigit():
        raise RuntimeError('Could not identify the foreground app process')
    return pid


docker_staged = False
try:
    if args.upgrade_running_desktop:
        pid = mobile_terminal()
    else:
        install_hap()
        pid = cold_boot(args.start_space or args.runtime_space)
    runtime_space = verify_runtime_space() if args.runtime_space else None
    command('cat /proc/1/comm', r'^systemd$')
    command('tty', r'^/dev/hvc0$')
    command('dpkg --print-architecture', r'^arm64$')
    version = re.search(r'^13\.\d+$', command('cat /etc/debian_version', r'^13\.\d+$'), re.M)[0]
    root = command('df -Pk /', r'^/dev/ubda1\s')
    root_kib = int(re.search(r'^/dev/ubda1\s+(\d+)', root, re.M)[1])
    if root_kib < 800000:
        raise RuntimeError('use the expanded Debian starter for this package test')
    if download_required:
        download_line, downloaded_version = install_package()
    first_result = run_installed_package()
    marker_dir = f'"$HOME"/.harmosail-storage-{nonce}'
    marker = marker_dir + ('/验收.txt' if args.upgrade_running_desktop else '/check')
    contents = ('中文-' if args.upgrade_running_desktop else '') + nonce
    command(f'mkdir -m 700 {marker_dir} && echo {contents} > {marker} && sync && echo marker-saved',
            r'^marker-saved$')
    if args.docker:
        from uml_docker_check import docker_phase, stage_docker
        stage_docker(command, nonce)
        docker_staged = True
        docker_before = docker_phase(command, nonce, 'prepare', args.output)
    first_boot = boot_id()
    (args.output/'before-restart.txt').write_text(transcript)
    restart_notice = None
    if args.upgrade_running_desktop:
        if shell('pidof ' + BUNDLE) != pid:
            raise RuntimeError('The application process changed before the requested upgrade')
        install_hap()
        if 'successfully' not in shell(f'aa start -b {BUNDLE} -a EntryAbility'):
            raise RuntimeError('Could not open the updated HAP')
        new_pid = mobile_terminal()
        if new_pid == pid:
            raise RuntimeError('The upgrade did not start a new application process')
    elif args.background_restart:
        from uml_restart_check import verify_restart_notice
        restart_notice = verify_restart_notice(command, wait, shell, fixture_shell, boot_id,
                                              cold_boot, args.output, nonce, pid, first_boot)
        new_pid = restart_notice['subsequent_pid']
    else:
        new_pid = guest_reboot(pid) if args.reboot_installed_package else cold_boot()
    second_boot = boot_id()
    if first_boot == second_boot:
        raise RuntimeError('Linux boot ID did not change')
    command(f'cat {marker}', '^' + re.escape(contents) + '$')
    command(f'rm -- {marker} && rmdir {marker_dir} && echo marker-removed', r'^marker-removed$')
    command('cat /proc/1/comm', r'^systemd$')
    version_pattern = '^' + re.escape(args.package) + r'\s+(\S+)$'
    release = command(f'dpkg-query -W {args.package}', version_pattern)
    package_version = re.search(version_pattern, release, re.M)[1]
    reopened_result = run_installed_package()
    if reopened_result != first_result:
        raise RuntimeError(f'Package output changed after reboot: {first_result!r} -> {reopened_result!r}')
    topology = verify_dual_cpu() if args.dual_cpu else None
    (args.output/'after-restart.txt').write_text(transcript)
    snapshot = '/data/local/tmp/harmosail-debian-' + nonce + '.jpeg'
    try:
        if 'success: snapshot' in shell('snapshot_display -f ' + snapshot):
            subprocess.run([*hdc,'file','recv',snapshot,str((args.output/'screen.jpeg').resolve())],check=True)
    finally:
        shell('rm -f ' + snapshot)
    performance = None
    if args.statistics:
        from uml_statistics_check import verify_statistics
        performance = verify_statistics(command, wait, shell, hdc, args.output, nonce)
    proof = dict(passed=True, model=shell('param get const.product.model'), application_pids=[pid,new_pid],
                 distribution='Debian '+version, architecture='arm64', init='systemd', tty='/dev/hvc0',
                 root_device='/dev/ubda1', rootfs_kib=root_kib, linux_boot_ids=[first_boot, second_boot],
                 restart_trigger='systemctl reboot' if args.reboot_installed_package else 'HDC force-stop and start',
                 file_survived_restart=True,
                 apt_transaction=download_required, package=args.package, package_version=package_version, stdout=reopened_result,
                 hap_sha256=hashlib.sha256(args.hap.read_bytes()).hexdigest())
    if download_required:
        if downloaded_version != package_version:
            raise RuntimeError('Reopened package version differs from the downloaded package')
        proof['mirror'] = args.apt_mirror
        proof['download'] = download_line
    if args.docker:
        docker_after = docker_phase(command, nonce, 'reopen', args.output)
        if docker_before['image'] != docker_after['image']:
            raise RuntimeError('Docker image changed between cold boots')
        docker_phase(command, nonce, 'cleanup', args.output)
        docker_staged = False
        proof['docker'] = dict(before=docker_before, after=docker_after)
    if args.upgrade_running_desktop:
        proof['restart_trigger'] = 'in-place HAP installation and launch'
        proof['utf8_file'] = dict(name='验收.txt', contents=contents)
    if topology:
        proof['cpu_topology'] = topology
    if restart_notice is not None:
        proof['restart_trigger'] = 'background SIGKILL, then foreground force-stop and start'
        proof['restart_notice'] = restart_notice
    if args.background:
        from uml_background_check import verify_background
        proof['background'] = verify_background(command, wait, shell, args.output, nonce)
    if performance is not None:
        proof['statistics'] = performance
    if args.terminal_keys:
        proof['terminal_keys'] = verify_terminal_keys()
    if args.venus_memory:
        from uml_statistics_check import verify_venus_memory
        proof['venus_memory'] = verify_venus_memory(command, wait, shell, '/tmp/harmosail-venus-'+nonce, args.venus_memory)
    if args.graphics_memory:
        from uml_statistics_check import verify_graphics_memory
        proof['graphics_memory'] = verify_graphics_memory(command, wait, shell,
            '/tmp/harmosail-graphics-'+nonce, args.graphics_memory)
    if runtime_space:
        proof['storage_suspend'] = runtime_space
    if args.start_space or args.runtime_space:
        proof['storage_start'] = dict(refused_mib=1535, started_mib=1536, same_process=True)
    if args.cpu_settings:
        proof['cpu_settings'] = verify_cpu_settings()
    report.write_text(json.dumps(proof, indent=2)+'\n')
    print(report.read_text())
finally:
    try:
        if docker_staged:
            docker_phase(command, nonce, 'cleanup', args.output)
    finally:
        if owns_storage_fixture:
            fixture_shell(f'rm {storage_fixture}')
        (args.output/'console.txt').write_text(transcript)
        shell('rm -f ' + layout)
