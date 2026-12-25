"""Recognize stock Android init milestones in a full or rolling guest console."""
import re

LATE_STAGES = ('framework-start', 'system-server', 'boot-complete')
STAGES = ('first-stage', 'second-stage', 'apex-bootstrap', 'userdata', *LATE_STAGES)
PATTERNS = {
    'first-stage': r'init: init first stage started!',
    'second-stage': r'init: init second stage started!',
    'apex-bootstrap': r"init: Service 'apexd-bootstrap' [^\n]*exited with status 0\b",
    'userdata': r'__mount\(source=/dev/block/by-name/userdata,target=/data,type=ext4\)=0: Success',
    'zygote': r"init: \.\.\. started service 'zygote' has pid [1-9][0-9]*",
    'surface-composer': r'servicemanager: Caller\(pid=[0-9]+,uid=1000,sid=u:r:surfaceflinger:s0\) Found android\.hardware\.graphics\.composer3\.IComposer/default',
    'system-server': r'servicemanager: Caller\(pid=[1-9][0-9]*,uid=1000,sid=u:r:system_server:s0\) Found ',
    'boot-complete': r'init: processing action \(sys\.boot_completed=1\) from \(/|^HARMOSAIL_BOOT=1 SYSTEM_SERVER=[1-9][0-9]*\r?$',

    'system_partitions': r'ubda: ubda1 ubda2 ubda3 ubda4 ubda5 ubda6 ubda7\b',
    'data_partitions': r'ubdb: ubdb1 ubdb2 ubdb3\b',
}
for bits in (32, 64):
    for suffix in ('', '_vendor'):
        name = f'boringssl_self_test{bits}{suffix}'
        PATTERNS[name] = rf"init: Service '{name}' [^\n]*exited with status 0\b"

PATTERNS = {name: re.compile(pattern, re.M) for name, pattern in PATTERNS.items()}


def observe(report, serial):
    for name, pattern in PATTERNS.items():
        if not report.get(name):
            report[name] = bool(pattern.search(serial))


def reached(report, stage):
    if stage == 'userdata' or stage in LATE_STAGES:
        required = ('apex-bootstrap', 'userdata', *(k for k in PATTERNS if k.startswith('boringssl_')))
        if not all(report.get(name) for name in required):
            return False
    if stage == 'framework-start':
        return bool(report.get('zygote') and report.get('surface-composer'))
    return bool(report.get(stage))
