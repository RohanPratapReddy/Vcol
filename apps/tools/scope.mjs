// Two sets of styles in one window. Inside the hub those of the database app hold only below .db (hub/database.css), inside the database app those of
// the viewers only below .vw (database/src/viewers.css). Made anew with every build, never committed.
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = join(dirname(fileURLToPath(import.meta.url)), '..');
const read = (from, names) => names.map((n) => readFileSync(join(here, from, `${n}.css`), 'utf8')).join('\n').replace(/\/\*[\s\S]*?\*\//g, '');

/** Commas between selectors, not those inside (). */
function split(s) {
  const out = [''];
  let deep = 0;
  for (const c of s) {
    if (c === '(' || c === '[') deep++;
    if (c === ')' || c === ']') deep--;
    if (c === ',' && !deep) out.push('');
    else out[out.length - 1] += c;
  }
  return out.map((x) => x.trim()).filter(Boolean);
}
let box = '';
function below(sel) {
  const root = /^(:root(?:\[[^\]]*\]|:[a-z-]+(?:\([^)]*\))?)*)\s*(.*)$/s.exec(sel);
  if (root) return root[2] ? `${root[1]} ${box} ${root[2]}` : root[1];
  const page = /^(?:html|body)(?=$|[\s:.[>])\s*(.*)$/s.exec(sel);
  if (page) return `${box} ${page[1]}`.trim();
  // parts of the app stand on the element with .db itself, too
  return `${box} ${sel}`;
}
function walk(css) {
  let out = '';
  let k = 0;
  while (k < css.length) {
    const open = css.indexOf('{', k);
    if (open < 0) break;
    const semi = css.indexOf(';', k);
    if (semi >= 0 && semi < open && css.slice(k, semi).trim().startsWith('@')) {
      out += `${css.slice(k, semi + 1).trim()}\n`;
      k = semi + 1;
      continue;
    }
    let deep = 1;
    let end = open + 1;
    for (; end < css.length && deep; end++) deep += css[end] === '{' ? 1 : css[end] === '}' ? -1 : 0;
    if (deep) throw new Error('a { without its }');
    const head = css.slice(k, open).trim();
    const body = css.slice(open + 1, end - 1);
    if (/^@(media|supports|layer|container)/.test(head)) out += `${head} {\n${walk(body)}}\n`;
    else if (head.startsWith('@')) out += `${head} {${body}}\n`;
    else out += `${split(head).map(below).join(',\n')} {${body}}\n`;
    k = end;
  }
  return out;
}
function make(to, name, from, names) {
  box = name;
  writeFileSync(join(here, to), `/* made by apps/tools/scope.mjs from ${from}; not written by hand */\n${walk(read(from, names))}`);
}
make('hub/database.css', '.db', 'database/src/styles', ['tokens', 'base', 'frame', 'grid', 'panels', 'editor', 'views', 'settings', 'window']);
make('database/src/viewers.css', '.vw', '../packages/common/styles', ['tokens', 'base', 'frame', 'parts', 'viewers', 'sheets', 'narrow']);
