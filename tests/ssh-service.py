#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check rejected keys and asynchronous failures cannot leave a busy switch."""
import base64
from pathlib import Path
import sys
import time
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'native/terminal'))
from ssh_service import SshService, public_key


class SshStateTests(unittest.TestCase):
    def test_reject_private_keys_and_options(self):
        for value in ('', '-----BEGIN OPENSSH PRIVATE KEY-----', 'command="sh" ssh-ed25519 AAAA',
                      'ssh-ed25519 invalid!', 'ssh-ed25519 AAAA\nssh-rsa BBBB'):
            with self.assertRaises(ValueError):
                public_key(value)
        service = SshService()
        try:
            state = service.request(True, 'invalid')
            self.assertFalse(state['busy'])
            self.assertFalse(state['enabled'])
            self.assertTrue(state['message'])
        finally:
            service.close()

    def test_failure_allows_retry(self):
        kind = b'ssh-ed25519'
        key = 'ssh-ed25519 '+base64.b64encode(len(kind).to_bytes(4,'big')+kind+b'\0\0\0\x20'+b'x'*32).decode()
        service = SshService()
        def fail(*args): raise RuntimeError('test failure')
        service.apply = fail
        try:
            service.request(True, key)
            deadline = time.monotonic()+2
            while service.snapshot()['busy'] and time.monotonic() < deadline:
                service.poll();time.sleep(.01)
            self.assertFalse(service.snapshot()['busy'])
            self.assertFalse(service.snapshot()['enabled'])
            self.assertTrue(service.snapshot()['message'])
            service.apply = lambda *args: None
            service.request(False)
            while service.snapshot()['busy'] and time.monotonic() < deadline:
                service.poll();time.sleep(.01)
            self.assertFalse(service.snapshot()['busy'])
            self.assertEqual(service.snapshot()['message'], '')
        finally:
            service.close()


if __name__ == '__main__': unittest.main()
