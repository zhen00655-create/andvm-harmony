"""Distinguish a resumed Debian session from an app process terminated in the background."""
import re
import time

from uml_device_ui import position


def verify_restart_notice(command, wait, shell, app_shell, boot_id, cold_boot, output, token, pid, first_boot):
    bundle = 'cn.garychang.harmonsail'
    path = '/root/.harmosail-restart-' + token

    def markers():
        result = app_shell('ls -a data/storage/el2/base/haps/entry/files')
        return {s for s in result.splitlines() if s.startswith('.harmosail-background-')}

    previous = markers()

    def check_edge():
        shell('uitest uiInput keyEvent Home')
        until = time.monotonic() + 15
        while time.monotonic() < until:
            mission = shell('aa dump -l').split('Mission ID #')
            hidden = any(bundle + ':' in m.splitlines()[0] and 'state #BACKGROUND' in m for m in mission if m.strip())
            if hidden and shell('pidof ' + bundle) == pid and len(markers() - previous) == 1:
                return (markers() - previous).pop()
            time.sleep(.2)
        raise RuntimeError('background transition or disk marker missing')

    def start():
        if 'successfully' not in shell(f'aa start -b {bundle} -a EntryAbility'):
            raise RuntimeError('unable to reopen HarmoSail')

    def click(key):
        n = wait(lambda n: key in n, key)
        shell('uitest uiInput click ' + position(n[key]))

    command(f'HARMOSAIL_MEMORY={token}; echo {token} >{path}; sync; echo saved', '^saved$')
    try:
        mark = check_edge()
        time.sleep(3)
        start()
        wait(lambda n: n.get('uml-command', {}).get('enabled') == 'true', 'foreground thaw')
        command('echo $HARMOSAIL_MEMORY', '^' + token + '$')
        if boot_id() != first_boot or markers() != previous:
            raise RuntimeError('normal resume did not keep the guest or clear the background marker')
        n = wait(lambda n: 'uml-command' in n, 'foreground session')
        if 'uml-restart-notice' in n:
            raise RuntimeError('normal return showed a restart notice')

        if check_edge() != mark:
            raise RuntimeError('the active background disk changed')
        # Terminate only this connected application's verified process. This
        # simulates abrupt loss; it is not a system memory-pressure event.
        if shell('pidof ' + bundle) != pid or not pid.isdigit():
            raise RuntimeError('HarmoSail process changed before termination')
        result = shell('aa force-stop ' + bundle)
        if 'success' not in result.lower():
            raise RuntimeError('could not terminate the debug HAP: ' + result)
        until = time.monotonic() + 10
        while shell('pidof ' + bundle) == pid and time.monotonic() < until:
            time.sleep(.2)
        if shell('pidof ' + bundle) == pid or mark not in markers():
            raise RuntimeError('previous process or durable marker unexpected after termination')
        start()
        n = wait(lambda n: 'uml-restart-notice' in n, 'cold-start notice', 90)
        notice = n['uml-restart-notice']['text']
        wait(lambda n: 'root@debian:' in n.get('uml-console', {}).get('text', ''), 'rebooted Debian', 300)
        new_pid = shell('pidof ' + bundle)
        second_boot = boot_id()
        if new_pid == pid or not new_pid.isdigit() or first_boot == second_boot:
            raise RuntimeError('host and guest did not cold boot')
        if mark in markers():
            raise RuntimeError('consumed notice still on disk')
        command('cat ' + path, '^' + token + '$')
        command('echo mem-$HARMOSAIL_MEMORY', '^mem-$')
        click('uml-restart-dismiss')
        wait(lambda n: 'uml-restart-notice' not in n, 'notice dismissed')
        third_pid = cold_boot()
        n = wait(lambda n: 'uml-command' in n, 'clean subsequent launch')
        if 'uml-restart-notice' in n or third_pid == new_pid or markers() != previous:
            raise RuntimeError('notice repeated after a foreground cold restart')
        command('cat ' + path, '^' + token + '$')
        return dict(first_pid=pid, interrupted_restart_pid=new_pid, subsequent_pid=third_pid,
                    interrupted_boot_id=second_boot, persisted_file=True, original_variable_lost=True,
                    normal_return_preserved_memory=True, notice=notice, once=True, method='aa force-stop while backgrounded')
    finally:
        start()
        wait(lambda n: 'root@debian:' in n.get('uml-console', {}).get('text', ''), 'cleanup on Debian', 300)
        command(f'rm -f {path}; echo restart-check-cleaned', '^restart-check-cleaned$')
