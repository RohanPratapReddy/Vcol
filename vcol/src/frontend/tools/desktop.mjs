// One app as a program with a window of its own.
// node tools/desktop.mjs APP [dev]
import { execFileSync } from 'node:child_process';
import { join } from 'node:path';
import { APPS } from './apps.mjs';

const root = join(import.meta.dirname, '..');
const [app = 'hub', how] = process.argv.slice(2);
if (!(app in APPS)) throw new Error(`${app}: the apps are ${Object.keys(APPS).join(', ')}`);
const run = (...a) => execFileSync(process.execPath, a, { cwd: root, stdio: 'inherit' });
run('tools/scope.mjs');
if (how !== 'dev') {
  run('tools/build.mjs', app);
  run('schema-viewer/tools/licences.mjs', '--at', join(root, 'src-tauri'));
}
run('node_modules/@tauri-apps/cli/tauri.js', how === 'dev' ? 'dev' : 'build', ...(app === 'hub' ? [] : ['--config', `src-tauri/apps/${app}.json`]));
