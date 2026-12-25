#!/usr/bin/env python3
"""Check the source policy and the full Release APP structure; not a signature verifier."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import tempfile
from zipfile import BadZipFile, ZipFile

ROOT = Path(__file__).resolve().parents[1]
POLICY = Path('entry/src/main/resources/rawfile/privacy-policy.json')
PERMISSIONS = {
    'ohos.permission.INTERNET', 'ohos.permission.GET_NETWORK_INFO',
    'ohos.permission.APPROXIMATELY_LOCATION', 'ohos.permission.LOCATION',
    'ohos.permission.MICROPHONE', 'ohos.permission.VIBRATE',
}
LIMIT = 4 * 1024 ** 3


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_policy(policy):
    require(re.fullmatch(r'\d{4}-\d{2}-\d{2}', policy.get('version', '')), 'Missing policy version')
    require(bool(policy.get('operator', '').strip()), 'Missing public operator name')
    require(re.fullmatch(r'[^\s@]+@[^\s@]+\.[^\s@]+', policy.get('contact', '')), 'Missing contact email')
    require(len(policy.get('sections', [])) >= 1, 'Missing policy text')
    for section in policy['sections']:
        require(section.get('title') and section.get('body'), 'Incomplete policy section')
    serialized = json.dumps(policy, ensure_ascii=False)
    require(not any(marker in serialized for marker in ('TODO', '待填写', 'example.com', '{{')), 'Policy has placeholders')


def check_permissions(module):
    declared = module.get('requestPermissions', [])
    require({item['name'] for item in declared} == PERMISSIONS, 'Permissions differ from reviewed declaration')
    require(len(declared) == len(PERMISSIONS), 'Duplicate permission declarations')
    for permission in declared:
        if permission['name'] in {'ohos.permission.INTERNET', 'ohos.permission.GET_NETWORK_INFO', 'ohos.permission.VIBRATE'}:
            continue
        require(bool(permission.get('reason')), 'Sensitive permission needs a reason')
        require(permission.get('usedScene', {}).get('when') == 'inuse', 'Sensitive permissions must be foreground only')


def check_source(root=ROOT):
    policy = json.loads((root/POLICY).read_text())
    check_policy(policy)
    check_permissions(json.loads((root/'entry/src/main/module.json5').read_text())['module'])
    app = json.loads((root/'AppScope/app.json5').read_text())['app']
    require(app['bundleName'] == 'cn.garychang.harmonsail', 'Unexpected bundle name')
    require(isinstance(app['versionCode'], int) and app['versionCode'] > 0 and app['versionName'], 'Invalid version')
    return policy, app


def check_app(path, root=ROOT):
    policy, expected = check_source(root)
    require(path.stat().st_size <= LIMIT, 'APP exceeds 4 GiB')
    with ZipFile(path) as app:
        require(len(app.namelist()) == len(set(app.namelist())), 'Duplicate APP entries')
        modules = [item for item in app.infolist() if item.filename.endswith(('.hap', '.hsp'))]
        require(len(modules) == 1 and modules[0].filename.endswith('.hap'), 'Expected exactly one entry HAP')
        require('pack.info' in app.namelist(), 'Missing APP pack.info')
        require(modules[0].file_size <= LIMIT, 'HAP exceeds 4 GiB')
        # Spill large packages to disk rather than loading the Debian image into RAM.
        with tempfile.TemporaryFile() as stream:
            with app.open(modules[0]) as source:
                shutil.copyfileobj(source, stream)
            stream.seek(0)
            with ZipFile(stream) as hap:
                names = hap.namelist()
                require(len(names) == len(set(names)), 'Duplicate HAP entries')
                metadata = json.loads(hap.read('module.json'))
                application, module = metadata['app'], metadata['module']
                for key in ('bundleName', 'versionCode', 'versionName'):
                    require(application[key] == expected[key], 'Packaged app identity/version differs from source')
                require(application.get('debug') is False, 'HAP must explicitly disable debug')
                require(application.get('buildMode') == 'release', 'HAP build mode must be release')
                require(module.get('debug', False) is False, 'Module enables debug')
                require(module.get('type') == 'entry' and module.get('name') == 'entry', 'Unexpected module')
                require(set(module.get('deviceTypes', [])) == {'phone', 'tablet'}, 'Unexpected device types')
                check_permissions(module)
                require(json.loads(hap.read('resources/rawfile/privacy-policy.json')) == policy,
                        'Packaged privacy policy differs from source')
                for name in ('libharmosail.so', 'libharmosail_linux.so', 'libharmosail_kernarium_full.so',
                             'libharmosail_net.so', 'libharmosail_virtio.so'):
                    require('libs/arm64-v8a/' + name in names, 'Missing full native runtime: ' + name)
                for name in ('manifest.json', 'debian-13-plasma-wayland.erofs.zst'):
                    require('resources/rawfile/desktop/' + name in names, 'Missing bundled Debian: ' + name)
                require(not any('debian_aot' in name or 'libharmosail_blocks' in name or
                    'libharmosail_android' in name or 'libharmosail_linux_kernarium' in name for name in names),
                    'Unexpected alternate backend')
                require(not any(name.lower().endswith(('.p12', '.pfx', '.pem', '.key', '.keystore')) for name in names),
                        'Private signing material in HAP')
    with path.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    return digest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path, nargs='?')
    parser.add_argument('--source-only', action='store_true')
    args = parser.parse_args()
    if bool(args.app) == args.source_only:
        parser.error('provide an APP path or --source-only')
    try:
        if args.source_only:
            check_source()
            print('Release policy and permission declarations checked.')
        else:
            digest = check_app(args.app)
            print('Release APP structure checked; signature/distribution approval not checked.')
            print('SHA-256: ' + digest)
    except (ValueError, KeyError, OSError, BadZipFile) as error:
        parser.exit(1, 'Release check failed: ' + str(error) + '\n')


if __name__ == '__main__':
    main()
