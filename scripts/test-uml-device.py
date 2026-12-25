#!/usr/bin/env python3
"""Link the verified cloud object into a temporary signed HAP and read its UI output."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = 'cn.garychang.harmonsail'
HAP = Path('entry/build/default/outputs/default/HarmoSail.hap')


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def output(*args):
    return run(*args, capture_output=True, text=True, timeout=90).stdout


def build(project, artifact):
    # Stage tracked packaging inputs. Only the local build sees the signing profile.
    files = output('git', '-C', ROOT, 'ls-files', 'AppScope', 'entry', 'hvigor',
                   'hvigorfile.ts', 'build-profile.json5', 'oh-package.json5').splitlines()
    for name in files:
        target = project / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / name, target)
    (project / '.local').symlink_to(ROOT / '.local', target_is_directory=True)
    main = project / 'entry/src/main'
    fixture = ROOT / 'tests/uml/device'
    for name in ('bridge.cpp', 'CMakeLists.txt'):
        shutil.copy2(fixture / name, main / 'cpp' / name)
    shutil.copy2(artifact / 'early-console.o', main / 'cpp/early-console.o')
    (main / 'ets/pages/UmlBoot.ets').unlink(missing_ok=True)
    (main / 'resources/base/profile/main_pages.json').write_text(json.dumps({'src': ['pages/Index']}))
    (main / 'cpp/types/libharmosail/Index.d.ts').write_text('export const check: (value: number) => string;\n')
    shutil.copy2(fixture / 'Index.ets', main / 'ets/pages/Index.ets')
    shutil.copy2(fixture / 'EntryAbility.ets', main / 'ets/entryability/EntryAbility.ets')
    studio = Path(os.getenv('DEVECO_HOME', '/Applications/DevEco-Studio.app/Contents'))
    env = dict(os.environ)
    env.setdefault('DEVECO_SDK_HOME', str(studio / 'sdk'))
    env['PATH'] = ':'.join(str(studio / 'tools' / x / 'bin') for x in ('node', 'ohpm', 'hvigor')) + ':' + env['PATH']
    run('ohpm', 'install', cwd=project, env=env)
    run('hvigorw', '--mode', 'module', '-p', 'product=default', '-p', 'module=entry@default',
        '-p', 'buildMode=debug', 'assembleHap', '--no-daemon', cwd=project, env=env)


def visible_text(node):
    if node.get('attributes', {}).get('id') == 'uml-console':
        return node['attributes'].get('text', '')
    return next((text for child in node.get('children', []) if (text := visible_text(child))), '')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', required=True)
    parser.add_argument('--artifact', required=True, type=Path)
    args = parser.parse_args()
    artifact = args.artifact.resolve()
    run('shasum', '-a', '256', '-c', 'SHA256SUMS', cwd=artifact)
    if not (ROOT / HAP).exists():
        raise SystemExit('Build the signed standard HAP first so it can be restored after the test')
    out = ROOT / '.work/uml-device'
    out.mkdir(parents=True, exist_ok=True)
    report = out / 'report.json'
    report.unlink(missing_ok=True)
    hdc = ['hdc', '-t', args.target]
    def install(path):
        reply = output(*hdc, 'install', path)
        if 'install bundle successfully' not in reply:
            raise RuntimeError(reply)
    def shell(command):
        return output(*hdc, 'shell', command).strip()
    def start(parameters=''):
        reply = shell(f'aa start -b {BUNDLE} -a EntryAbility {parameters}')
        if 'successfully' not in reply:
            raise RuntimeError(reply)
    with tempfile.TemporaryDirectory(prefix='probe-', dir=out) as temp:
        project = Path(temp)
        build(project, artifact)
        nonce = secrets.token_hex(4)
        tree = f'/data/local/tmp/harmosail-console-{nonce}.json'
        install(project / HAP)
        try:
            shell(f'aa force-stop {BUNDLE}')
            start(f'--ps challenge {nonce}')
            deadline = time.monotonic() + 30
            text = ''
            while time.monotonic() < deadline:
                if 'saved to' in shell(f'uitest dumpLayout -b {BUNDLE} -p {tree}'):
                    text = visible_text(json.loads(shell(f'cat {tree}'))).strip()
                    if text:
                        break
                time.sleep(.3)
            if not re.fullmatch(r'UML 6\.18\.60\S* early console ' + nonce, text):
                raise RuntimeError(f'Unexpected console response {text!r}, challenge {nonce}')
            result = {'passed': True, 'stage': 'early-console-only', 'text': text,
                      'model': shell('param get const.product.model'), 'api': shell('param get const.ohos.apiversion'),
                      'hap_sha256': hashlib.sha256((project / HAP).read_bytes()).hexdigest(),
                      'object_sha256': hashlib.sha256((artifact / 'early-console.o').read_bytes()).hexdigest(),
                      'sources': (artifact / 'source.txt').read_text().splitlines()}
        finally:
            shell(f'rm -f {tree}')
            install(ROOT / HAP)
            start()
        report.write_text(json.dumps(result, indent=2) + '\n')
        print(report.read_text())


if __name__ == '__main__':
    main()
