"""Drive the Debian Docker fixture through the guest serial terminal."""
import base64
import gzip
from pathlib import Path
import re


def stage_docker(command, nonce):
    directory = '/var/tmp/harmosail-docker-'+nonce
    command(f'mkdir -m 700 {directory} && echo docker-directory', r'^docker-directory$')
    try:
        source = Path(__file__).resolve().parents[1]/'tests/guest/debian-docker.sh'
        payload = gzip.compress(source.read_bytes())
        for offset in range(0, len(payload), 1100):
            chunk = base64.b64encode(payload[offset:offset+1100]).decode()
            command(f'echo {chunk} | base64 -d >>{directory}/fixture.gz && echo chunk-{offset}', f'^chunk-{offset}$')
        command(f'gzip -dc {directory}/fixture.gz >{directory}/fixture.sh && echo fixture-ready', r'^fixture-ready$')
    except Exception:
        command(f'rm -r {directory} && echo stage-cleaned', r'^stage-cleaned$')
        raise


def docker_phase(command, nonce, phase, destination):
    directory = '/var/tmp/harmosail-docker-'+nonce
    # Store output in /tmp because cleanup removes the fixture directory.
    log = '/tmp/harmosail-docker-'+nonce+'.log'
    text = command(f'sh {directory}/fixture.sh {phase} {nonce} >{log} 2>&1; rc=$?; '
                   f'tail -24 {log}; rm -f {log}; echo docker-status=$rc', r'^docker-status=\d+$', 480)
    (destination/f'docker-{phase}.txt').write_text(text)
    if not re.search(r'^docker-status=0$', text, re.M):
        raise RuntimeError(f'Docker {phase} failed:\n'+text[-1400:])
    if phase == 'cleanup':
        return
    required = ('container-pid=1', 'container-hostname=harmosail-container', 'volume-marker='+nonce,
                'container-http=Microsoft Connect Test', 'published-http='+nonce)
    image = re.search(r'^container-image=(sha256:[0-9a-f]{64})$', text, re.M)
    interface = re.search(r'^\s*inet (\d+\.\d+\.\d+\.\d+/\d+)\b', text, re.M)
    engine = re.search(r'^engine=(\S+) storage=(\S+) cgroup=(\d+)$', text, re.M)
    if not image or not interface or not engine or any(line not in text.splitlines() for line in required):
        raise RuntimeError('Incomplete response from container: '+text[-1400:])
    return dict(engine=engine[1], storage_driver=engine[2], cgroup_version=int(engine[3]),
                image=image[1], ipv4=interface[1], pid=1, hostname='harmosail-container',
                http_body='Microsoft Connect Test', published_http=nonce, volume_marker=nonce)
