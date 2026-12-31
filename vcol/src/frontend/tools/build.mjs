// Builds the apps one after the other, so that no more memory is taken than one of them needs, and packs them.
// node tools/build.mjs [APP ..]      without a name: all of them
import { execFileSync } from 'node:child_process';
import { join } from 'node:path';
import { APPS } from './apps.mjs';

const root = join(import.meta.dirname, '..');
const want = process.argv.slice(2);
for (const a of want) if (!(a in APPS)) throw new Error(`${a}: the apps are ${Object.keys(APPS).join(', ')}`);
for (const a of want.length ? want : Object.keys(APPS)) execFileSync(process.execPath, [join(root, 'node_modules/@angular/cli/bin/ng.js'), 'build', a], { cwd: root, stdio: 'inherit' });
if (!want.length) execFileSync(process.execPath, [join(root, 'tools/pack.mjs')], { stdio: 'inherit' });
