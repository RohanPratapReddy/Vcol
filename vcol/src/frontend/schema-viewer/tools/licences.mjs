// The licences of everything that is built into the desktop program -> src-tauri/licences.txt, which is packed with it.
// node tools/licences.mjs [TARGET]     the crates come from the lock file; their texts are where cargo keeps them
import { execFileSync } from 'node:child_process';
import { readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

const at = join(import.meta.dirname, '..', 'src-tauri');
const cargo = (...a) => execFileSync('cargo', a, { cwd: at, encoding: 'utf8', maxBuffer: 1 << 28 });
const target = process.argv[2] ?? process.env.TAURI_ENV_TARGET_TRIPLE ?? cargo('-vV').match(/^host: (.+)$/m)?.[1] ?? execFileSync('rustc', ['-vV'], { encoding: 'utf8' }).match(/^host: (.+)$/m)[1];
const used = new Set(cargo('tree', '--locked', '-e', 'normal', '--target', target, '--prefix', 'none', '-f', '{p}').split('\n').map((l) => l.split(' ').slice(0, 2).join(' v').replace('vv', 'v')));
const all = JSON.parse(cargo('metadata', '--locked', '--format-version', '1')).packages.filter((p) => p.source && used.has(`${p.name} v${p.version}`));
const texts = new Map(); // the same text once, with all that have it
const without = [];
for (const p of all.sort((a, b) => (a.name < b.name ? -1 : 1))) {
  const dir = dirname(p.manifest_path);
  const files = readdirSync(dir).filter((f) => /^(licen[cs]e|copying|copyright|notice|unlicense)/i.test(f) && /^[^.]+(\.(md|txt)|[-_.](mit|apache|bsd|unicode|zlib|0bsd)[^/]*)?$/i.test(f));
  let found = 0;
  for (const f of files) {
    let t;
    try {
      t = readFileSync(join(dir, f), 'utf8').replace(/\r/g, '').trim();
    } catch {
      continue; // a folder
    }
    if (t.length < 40) continue;
    found++;
    if (!texts.has(t)) texts.set(t, []);
    texts.get(t).push(`${p.name} ${p.version}`);
  }
  if (!found) without.push(p);
}
const mpl = all.filter((p) => /MPL/.test(p.license ?? ''));
const line = (p) => `  ${p.name} ${p.version}   ${p.license ?? 'see its source'}   https://crates.io/crates/${p.name}/${p.version}`;
const out = [
  'Vcol is licensed under the Apache License 2.0. Built into this program are the works of others:',
  all.map(line).join('\n'),
  `Under the Mozilla Public License 2.0 (https://mozilla.org/MPL/2.0/), unchanged. Their source can be had at these addresses:\n${mpl.map(line).join('\n')}`,
  `Without a text of their own in the package; the terms are those named above:\n${without.map((p) => `${line(p)}   ${(p.authors ?? []).map((a) => a.replace(/ *<.*>/, '')).join(', ')}`).join('\n')}`,
  ...[...texts].map(([t, who]) => `${who.join(', ')}\n\n${t}`),
].join(`\n\n${'-'.repeat(80)}\n\n`);
writeFileSync(join(at, 'licences.txt'), out + '\n');
console.log(`${all.length} crates, ${texts.size} texts, ${without.length} without one, ${Math.round(out.length / 1000)} kB, for ${target}`);
