"""Exercise the guest allocator and read its sparse RAM backing through ArkUI."""
import re
import time

from uml_device_ui import position


def check_backing(nonce, command, wait, shell):
    def click(label):
        node = wait(lambda ns: label in ns, label)[label]
        shell('uitest uiInput click '+position(node))

    def sample():
        click('uml-memory')
        click('查看当前内存')
        prefix = '来宾内存容量 '
        nodes = wait(lambda ns: any(k.startswith(prefix) for k in ns), 'live RAM allocation')
        message = next(k for k in nodes if k.startswith(prefix))
        click('关闭')
        match = re.fullmatch(r'来宾内存容量 (\d+) MiB\s+内存后备文件已分配 (\d+(?:\.\d+)?) MiB', message)
        if not match:
            raise RuntimeError(message)
        return int(match[1]), float(match[2])

    path = '/tmp/harmosail-reclaim-'+nonce
    command(f'mkdir {path} && mount -t tmpfs -o size=80m tmpfs {path} && echo mounted', r'^mounted$')
    try:
        allocate = f'dd if=/dev/zero of={path}/blob bs=1M count=48'
        command(f'echo {nonce} >{path}/keep && {allocate} && echo allocated', r'^allocated$')
        capacity, before = sample()
        command(f'rm {path}/blob && echo freed', r'^freed$')
        end = time.monotonic()+50
        while True:
            current_capacity, after = sample()
            if capacity != current_capacity:
                raise RuntimeError('RAM capacity changed during reclaim')
            if before-after >= 8:
                break
            if time.monotonic() >= end:
                raise RuntimeError(f'Sparse RAM backing stayed at {after} MiB after freeing 48 MiB ({before} MiB allocated)')
            time.sleep(1)
        command(f'{allocate} && test "$(cat {path}/keep)" = {nonce} && echo reused', r'^reused$')
        return dict(capacity_mib=capacity, allocated_mib=before, after_free_mib=after,
                    released_mib=round(before-after, 1), reallocated_mib=48)
    finally:
        command(f'umount {path} && rmdir {path} && echo unmounted', r'^unmounted$')
