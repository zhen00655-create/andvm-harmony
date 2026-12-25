#!/usr/bin/env python3
"""Exercise the signed desktop HAP's live tabs and command draft on a connected phone."""
import argparse
import base64
import json
from pathlib import Path
import re
import secrets
import shlex
import subprocess
import time
from uml_device_ui import console_delta, controls, position


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', required=True)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--octal-commands', action='store_true',
                        help='quote shell commands for a composing input method; test text and keys as entered')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    report = args.output / 'navigation.json'
    if report.exists():
        parser.error('choose a new output directory')
    temporary = '/data/local/tmp/harmosail-nav-' + secrets.token_hex(8) + '.json'
    bundle = 'cn.garychang.harmonsail'

    def shell(command):
        return subprocess.check_output(['hdc', '-t', args.target, 'shell', command],
                                       text=True, timeout=25).strip()

    def wait_control(key, matches=lambda node: True, seconds=45):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            try:
                if 'saved to' in shell(f'uitest dumpLayout -b {bundle} -p {temporary}'):
                    nodes = controls(json.loads(shell('cat ' + temporary)))
                    if key == 'uml-console' and 'uml-prompt' in nodes:
                        raise RuntimeError('Scrollback and active output still use separate text controls')
                    node = nodes.get(key)
                    if node and matches(node):
                        return node
            except (ValueError, subprocess.TimeoutExpired, subprocess.CalledProcessError):
                pass
            time.sleep(.4)
        raise RuntimeError(f'Control did not reach expected state: {key}')

    def tap(key):
        shell('uitest uiInput click ' + position(wait_control(key, lambda n: n.get('enabled') == 'true')))

    def configure_shortcuts():
        # Only append test keys to an idle default bar. Preserve the user's key size.
        expected = {'uml-control-keys', 'uml-interrupt', 'uml-send'} | {'uml-shortcut-' + str(i) for i in range(5)}
        shell(f'uitest dumpLayout -b {bundle} -p {temporary}')
        nodes = controls(json.loads(shell('cat ' + temporary)))
        if not expected.issubset(nodes) or any(k.startswith(('terminal-key-', 'terminal-pc-')) for k in nodes):
            raise RuntimeError('Run on a test session with the default terminal shortcuts.')
        tap('mobile-settings')
        tap('menu-shortcuts')
        tap('shortcut-add-Switch')
        wait_control('shortcut-slot-8')
        tap('shortcut-add-Hide')
        wait_control('shortcut-slot-9')
        tap('settings-done')
        wait_control('terminal-key-Switch')
        wait_control('terminal-key-Hide')

    def shortcuts_wrapped():
        # The system IME changes height, not the width available to the shortcut bar.
        shell(f'uitest dumpLayout -b {bundle} -p {temporary}')
        nodes = controls(json.loads(shell('cat ' + temporary)))
        first = position(nodes['uml-control-keys']).split()[1]
        last = position(nodes['terminal-key-Hide']).split()[1]
        return first != last

    def remove_test_shortcuts():
        tap('mobile-settings')
        tap('menu-shortcuts')
        tap('shortcut-slot-9')
        wait_control('shortcut-add-Hide')
        tap('shortcut-slot-8')
        wait_control('shortcut-add-Switch')
        tap('settings-done')

    def stage(text):
        field = wait_control('uml-command', lambda n: not n.get('text'))
        if field.get('focused') != 'true':
            tap('uml-command')
            field = wait_control('uml-command', lambda n: n.get('focused') == 'true')
        shell('uitest uiInput inputText ' + position(field) + ' ' + shlex.quote(text))
        wait_control('uml-command', lambda n: n.get('text') == text)

    def shell_text(program):
        # Bash decodes these arguments after the phone has entered them. The
        # guest command and its output are identical in both input modes.
        if args.octal_commands:
            def quote(word):
                digits = ''.join(f'\\{byte:03o}' for byte in word.encode('utf-8'))
                return "$'" + digits + "'"
            return ' '.join(quote(word) for word in ('bash', '-c', program))
        return 'echo ' + base64.b64encode(program.encode()).decode() + ' | base64 -d | bash'

    def verify_terminal_input():
        token = secrets.token_hex(8)
        text = '中文'
        expected = text.encode('utf-8') + b'\t\x1b[D\x1b[A\x1b[B\x1b[C\x0c\x03'
        # Read from the guest TTY before canonical processing. Restore its
        # original settings on timeout, shell exit, or an interrupted test.
        reader = (
            "set -e; saved=$(stty -F /dev/tty -g); "
            "trap 'stty -F /dev/tty $saved' EXIT; "
            "stty -F /dev/tty raw -echo; "
            f"printf 'ready-{token}\\r\\n'; "
            f"timeout --foreground 120 dd if=/dev/tty bs=1 count={len(expected)} status=none | "
            f"od -An -v -w32 -tx1; printf '\\rdone-{token}\\r\\n'"
        )
        stage(shell_text(reader))
        tap('uml-send')
        wait_control('uml-console', lambda n: 'ready-' + token in n.get('text', '').splitlines())
        stage(text)
        for index in range(5):
            tap('uml-shortcut-' + str(index))
        tap('terminal-key-Switch')
        tap('uml-control-keys')
        tap('terminal-pc-l')
        tap('uml-interrupt')
        tap('terminal-key-Switch')
        node = wait_control('uml-console', lambda n: 'done-' + token in n.get('text', '').splitlines())
        received = node['text'].split('ready-' + token + '\n')[-1].split('done-' + token)[0].strip()
        if ''.join(received.split()) != expected.hex():
            raise RuntimeError(f'Unexpected guest TTY bytes: {received!r}')
        return received

    def verify_progress_redraw():
        token = secrets.token_hex(6)
        stale = 'loading-' + token
        final = '100%-' + token
        # Escape sequences and stale text must not be present in the echoed command.
        program = f"printf '{stale} extra bytes\\r35%%\\033[K'; sleep .4; printf '\\r100%%-{token}\\033[K\\n'"
        stage(shell_text(program))
        tap('uml-send')
        node = wait_control('uml-console', lambda n: final in n.get('text', '').splitlines())
        if stale in node['text'] or '35%' in node['text'].splitlines():
            raise RuntimeError('Overwritten progress is still visible in the terminal')
        return final

    def verify_continuous_output():
        # A terminal holds at most 200 live rows. A single selection surface
        # must contain both the first line in scrollback and the latest output.
        count = 216
        token = secrets.token_hex(3)
        expected = [f'{token}-{number:03d}' for number in range(1, count + 1)]
        stage(shell_text(f"printf '{token}-%03d\\n' {{1..{count}}}"))
        tap('uml-send')
        node = wait_control('uml-console', lambda n: expected[-1] in n.get('text', '').splitlines())
        if '\n'.join(expected) not in node['text']:
            raise RuntimeError('Terminal output is discontinuous across scrollback and the live screen')
        return count

    try:
        wait_control('uml-console', lambda n: 'debian@debian:' in n.get('text', ''), 480)
        field = wait_control('uml-command')
        if field.get('text'):
            raise RuntimeError('The terminal already has a draft. Run on an idle test session.')
        configure_shortcuts()
        wrapped = shortcuts_wrapped()
        draft = shell_text('uname -m') if args.octal_commands else 'uname -m'
        stage(draft)
        if shortcuts_wrapped() != wrapped:
            raise RuntimeError('Opening the system keyboard changed shortcut wrapping')
        tap('terminal-key-Hide')
        tap('terminal-return')
        keyboard_position = position(wait_control('terminal-expand'))
        tap('terminal-pager')
        for button in ('terminal-page-up', 'terminal-page-down', 'terminal-latest'):
            wait_control(button, lambda n: n.get('enabled') == 'true')
        if position(wait_control('terminal-expand')) != keyboard_position:
            raise RuntimeError('The keyboard button moved when paging was enabled')
        tap('terminal-select')
        # A short tap on the transcript must also restore the phone editor.
        tap('uml-console')
        wait_control('uml-command', lambda n: n.get('text') == draft and n.get('focused') == 'true')
        tap('terminal-key-Hide')
        tap('terminal-expand')
        wait_control('uml-command', lambda n: n.get('text') == draft)
        tap('mobile-desktop')
        wait_control('uml-display')
        tap('mobile-settings')
        wait_control('settings-done')
        tap('settings-done')
        tap('mobile-terminal')
        wait_control('uml-command', lambda n: n.get('text') == draft)
        previous = wait_control('uml-console').get('text', '')
        tap('uml-send')
        wait_control('uml-console', lambda n: re.search(r'^aarch64$', console_delta(previous, n.get('text', '')), re.M))
        progress = verify_progress_redraw()
        continuous_lines = verify_continuous_output()
        tty_bytes = verify_terminal_input()
        remove_test_shortcuts()
        report.write_text(json.dumps(dict(draft=draft, guest_stdout='aarch64',
                                          returned_from_desktop=True, settings_closed=True,
                                          continuous_lines=continuous_lines, guest_tty_hex=tty_bytes,
                                          redrawn_line=progress), indent=2) + '\n')
        print(report)
    finally:
        shell('rm -f ' + temporary)


if __name__ == '__main__':
    main()
