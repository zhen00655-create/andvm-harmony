#!/usr/bin/env python3
"""Synthetic package regressions for the distribution structure checks."""
import copy
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('release_check', ROOT/'scripts/check-release-app.py')
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)


class ReleaseApp(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        for name in (check.POLICY, Path('AppScope/app.json5'), Path('entry/src/main/module.json5')):
            destination = self.root/name
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes((ROOT/name).read_bytes())
        self.policy, self.identity = check.check_source(self.root)
        self.module = json.loads((self.root/'entry/src/main/module.json5').read_text())['module']
        self.metadata = {'app': {**self.identity, 'debug': False, 'buildMode': 'release'}, 'module': self.module}

    def package(self, mutate=lambda files: None, extra_module=False):
        files = {'module.json': json.dumps(self.metadata),
                 'resources/rawfile/privacy-policy.json': json.dumps(self.policy)}
        for name in ('libharmosail.so', 'libharmosail_linux.so', 'libharmosail_kernarium_full.so',
                     'libharmosail_net.so', 'libharmosail_virtio.so'):
            files['libs/arm64-v8a/' + name] = b'synthetic library; not executable'
        for name in ('manifest.json', 'debian-13-plasma-wayland.erofs.zst'):
            files['resources/rawfile/desktop/' + name] = b'synthetic disk fixture'
        mutate(files)
        data = io.BytesIO()
        with ZipFile(data, 'w') as hap:
            for name, value in files.items():
                hap.writestr(name, value)
        path = self.root/'fixture.app'
        with ZipFile(path, 'w') as app:
            app.writestr('pack.info', '{}')
            app.writestr('entry.hap', data.getvalue())
            if extra_module:
                app.writestr('unexpected.hap', data.getvalue())
        return path

    def test_full_release_structure(self):
        self.assertEqual(len(check.check_app(self.package(), self.root)), 64)

    def test_reject_debug_and_ambiguous_mode(self):
        for debug, mode in ((True, 'debug'), (False, 'debug'), (None, 'release')):
            with self.subTest(debug=debug, mode=mode):
                self.metadata['app'].update(debug=debug, buildMode=mode)
                with self.assertRaises(ValueError):
                    check.check_app(self.package(), self.root)

    def test_reject_stale_policy(self):
        self.policy['version'] = '2000-01-01'
        with self.assertRaisesRegex(ValueError, 'policy differs'):
            check.check_app(self.package(), self.root)

    def test_reject_unreviewed_permission(self):
        self.module['requestPermissions'].append({'name': 'ohos.permission.CAMERA'})
        with self.assertRaisesRegex(ValueError, 'Permissions differ'):
            check.check_app(self.package(), self.root)

    def test_reject_background_sensitive_permission(self):
        location = next(p for p in self.module['requestPermissions'] if p['name'] == 'ohos.permission.LOCATION')
        location['usedScene']['when'] = 'always'
        with self.assertRaisesRegex(ValueError, 'foreground'):
            check.check_app(self.package(), self.root)

    def test_reject_wrong_identity(self):
        self.metadata['app']['bundleName'] = 'org.example.fixture'
        with self.assertRaisesRegex(ValueError, 'identity/version'):
            check.check_app(self.package(), self.root)

    def test_reject_incomplete_runtime(self):
        with self.assertRaisesRegex(ValueError, 'Missing full native runtime'):
            check.check_app(self.package(lambda files: files.pop('libs/arm64-v8a/libharmosail_linux.so')), self.root)

    def test_reject_private_key(self):
        with self.assertRaisesRegex(ValueError, 'Private signing material'):
            check.check_app(self.package(lambda files: files.update({'resources/rawfile/test.key': 'fixture'})), self.root)

    def test_reject_unexpected_module(self):
        with self.assertRaisesRegex(ValueError, 'exactly one'):
            check.check_app(self.package(extra_module=True), self.root)

    def test_reject_missing_operator(self):
        policy = copy.deepcopy(self.policy)
        policy['operator'] = ''
        with self.assertRaisesRegex(ValueError, 'operator'):
            check.check_policy(policy)


if __name__ == '__main__':
    unittest.main()
