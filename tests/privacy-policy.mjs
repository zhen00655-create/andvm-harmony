import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { runInNewContext } from 'node:vm';
import test from 'node:test';

// Execute the actual policy/consent functions with in-memory Harmony services.
const source = readFileSync(new URL('../entry/src/main/ets/privacy/PrivacyPolicy.ets', import.meta.url), 'utf8');
const executable = stripTypeScriptTypes(source.replace(/^import .*;\n/gm, '').replace(/^export /gm, ''));
function fixture() {
  let policy = { version: '2026-12-06', operator: 'Fixture operator', contact: 'fixture@example.test',
    sections: [{ title: 'Fixture', body: 'Synthetic policy' }] };
  const state = new Map();
  const disk = new Map();
  let broken = false;
  let failWrite = false;
  const context = { resourceManager: { getRawFileContentSync: () => {
    if (broken) throw new Error('missing resource');
    return new TextEncoder().encode(JSON.stringify(policy));
  } } };
  const preferences = { getPreferencesSync: () => ({
    getSync: (key, fallback) => state.get(key) ?? fallback,
    putSync: (key, value) => state.set(key, value),
    flush: async () => {
      if (failWrite) throw new Error('disk unavailable');
      for (const [key, value] of state) disk.set(key, value);
    }
  }) };
  const util = { TextDecoder: { create: () => ({ decodeToString: bytes => new TextDecoder().decode(bytes) }) } };
  const api = runInNewContext(executable + '\n({hasPrivacyConsent, savePrivacyConsent})', { preferences, util });
  return { context, api, state, disk, breakResource: () => { broken = true; },
    update: () => { policy.version = '2026-12-07'; }, failWrite: () => { failWrite = true; } };
}

test('fresh install stays closed; consent persists and policy update requires consent again', async () => {
  const f = fixture();
  assert.equal(f.api.hasPrivacyConsent(f.context), false);
  await f.api.savePrivacyConsent(f.context, '2026-12-06');
  assert.equal(f.disk.get('acceptedVersion'), '2026-12-06');
  assert.equal(f.api.hasPrivacyConsent(f.context), true);
  f.update();
  assert.equal(f.api.hasPrivacyConsent(f.context), false);
});

test('withdrawal persists and unavailable policy fails closed', async () => {
  const f = fixture();
  await f.api.savePrivacyConsent(f.context, '2026-12-06');
  await f.api.savePrivacyConsent(f.context, '');
  assert.equal(f.disk.get('acceptedVersion'), '');
  assert.equal(f.api.hasPrivacyConsent(f.context), false);
  await f.api.savePrivacyConsent(f.context, '2026-12-06');
  f.breakResource();
  assert.equal(f.api.hasPrivacyConsent(f.context), false);
});

test('failed consent write does not leave an in-memory acceptance', async () => {
  const f = fixture();
  f.failWrite();
  await assert.rejects(f.api.savePrivacyConsent(f.context, '2026-12-06'));
  assert.equal(f.api.hasPrivacyConsent(f.context), false);
  assert.equal(f.disk.has('acceptedVersion'), false);
});
