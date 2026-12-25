"""Check guest work across automatic background grants on a connected phone."""
import re
import time


def verify_background(command, wait, shell, output, token):
    bundle = 'cn.garychang.harmonsail'
    pid = shell('pidof ' + bundle)
    path = '/tmp/harmosail-background-' + token
    marker = 'harmosail-auto-background-' + token

    def mission():
        for row in shell('aa dump -l').split('Mission ID #')[1:]:
            if bundle + ':' in row.splitlines()[0]:
                return re.search(r'\bstate #(\w+)', row)[1]
        return ''

    worker = f'for i in $(seq 1 90); do test -f {path}.on || break; date +%s >>{path}.ticks; sleep 1; done'
    command(f'touch {path}.on; ( {worker} ) >/dev/null 2>&1 & echo worker-ready', '^worker-ready$')
    samples = []
    try:
        command('echo ' + marker + ' >/dev/kmsg; echo marked', '^marked$')
        for cycle in range(2):
            start = int(shell('date +%s'))
            shell('uitest uiInput keyEvent Home')
            try:
                for _ in range(3):
                    time.sleep(5)
                    samples.append(dict(cycle=cycle, time=int(shell('date +%s')), state=mission()))
            finally:
                shell(f'aa start -b {bundle} -a EntryAbility')
                wait(lambda n: n.get('uml-command', {}).get('enabled') == 'true', 'foreground terminal')
            if shell('pidof ' + bundle) != pid:
                raise RuntimeError('host process changed')
            reply = command(f'cat {path}.ticks; echo ticks-end', '^ticks-end$')
            ticks = [int(t) for t in reply.splitlines() if t.isdigit()]
            active = [t for t in ticks if start + 3 <= t <= samples[-1]['time']]
            if len(set(active)) < 3 or any(s['state'] != 'BACKGROUND' for s in samples):
                raise RuntimeError('insufficient work during system-confirmed background interval')
        reply = command('dmesg | tail -120; echo power-log-end', '^power-log-end$')
        _, found, events = reply.partition(marker)
        if not found or 'PM: suspend entry' in events:
            raise RuntimeError('backgrounding actively suspended Debian')
        (output/'background-power.txt').write_text(events)
        return dict(automatic=True, cycles=2, observations=samples, same_process=True)
    finally:
        shell(f'aa start -b {bundle} -a EntryAbility')
        command(f'rm -f {path}.on {path}.ticks; echo worker-cleaned', '^worker-cleaned$')
