#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Inventory installed dependencies; retain package-local licenses and source URLs."""
import json,os,sys
from pathlib import Path
root=Path(sys.argv[1]);lock=json.loads((root/'package-lock.json').read_text())
rows=[];notices=[]
for rel,info in lock['packages'].items():
    if not rel or not (root/rel/'package.json').exists():continue
    package=root/rel;meta=json.loads((package/'package.json').read_text())
    assert info.get('integrity','').startswith('sha512-') and info['resolved'].startswith('https://registry.npmjs.org/')
    license_name=meta.get('license',info.get('license','UNKNOWN'))
    assert license_name != 'UNKNOWN', rel
    files=[]
    terms = ('license','licence','notice','copying','copyright')
    for directory, children, names in os.walk(package, followlinks=False):
        children[:] = sorted(name for name in children if name not in ('node_modules','.git'))
        for name in sorted(names):
            path = Path(directory)/name
            relative = path.relative_to(package)
            # Some bundled native/WASM components keep notices in a licenses/
            # directory instead of the npm package's top level.
            if path.is_symlink() or not any(term in str(relative).lower() for term in terms):continue
            data = path.read_bytes()
            if b'\0' in data:continue
            files.append(str(relative))
            notices.append('\n## '+meta['name']+' '+meta['version']+' — '+str(relative)+'\n'+data.decode(errors='replace'))
    rows.append(dict(name=meta['name'],version=meta['version'],license=license_name,source=info['resolved'],integrity=info['integrity'],repository=meta.get('repository'),notices=files))
(root/'DEPENDENCIES.json').write_text(json.dumps(rows,indent=2)+'\n')
(root/'THIRD-PARTY-NOTICES.txt').write_text('\n'.join(notices))
assert any(row['name']=='@deepseek-ai/dsh' and row['version']=='0.2.2-rc.5' for row in rows)
print('Verified dependency inventory:',len(rows),'packages')
