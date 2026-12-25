import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { runInNewContext } from 'node:vm';
import test from 'node:test';

const script = readFileSync(new URL('../kernel/uml/rootfs/plasma/repair-panel.js', import.meta.url), 'utf8');

function panel(location, initial) {
  const items = initial.map(type => ({ type }));
  return {
    location,
    widgets: () => items,
    addWidget(type) {
      const widget = { type, writeConfig(key, value) { this[key] = Array.from(value); } };
      items.push(widget);
      return widget;
    }
  };
}

test('repair the empty bottom panel once and pin Konsole', () => {
  const bottom = panel('bottom', []);
  const panels = () => [bottom];
  runInNewContext(script, { panels });
  runInNewContext(script, { panels });
  assert.deepEqual(bottom.widgets().map(w => w.type),
    ['org.kde.plasma.kickoff', 'org.kde.plasma.icontasks', 'org.kde.plasma.digitalclock']);
  assert.deepEqual(Array.from(bottom.widgets()[1].launchers), ['applications:org.kde.konsole.desktop']);
});

test('preserve populated, repositioned and multiple panels', () => {
  for (const layout of [[panel('bottom', ['custom'])], [panel('top', [])],
    [panel('bottom', []), panel('left', ['custom'])], []]) {
    const before = JSON.stringify(layout.map(p => p.widgets()));
    runInNewContext(script, { panels: () => layout });
    assert.equal(JSON.stringify(layout.map(p => p.widgets())), before);
  }
});
