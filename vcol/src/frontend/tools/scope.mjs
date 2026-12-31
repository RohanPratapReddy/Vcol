// Puts the styles of the database app (schema-viewer) below .db, so that they hold only inside it: hub/database.css. Made anew with every build, never committed.
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = join(dirname(fileURLToPath(import.meta.url)), '..');
const from = join(here, 'schema-viewer/src/styles');
const text = ['tokens', 'base', 'frame', 'grid', 'panels', 'editor', 'views', 'settings', 'window'].map((n) => readFileSync(join(from, `${n}.css`), 'utf8')).join('\n').replace(/\/\*[\s\S]*?\*\//g, '');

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
function below(sel) {
  const root = /^(:root(?:\[[^\]]*\]|:[a-z-]+(?:\([^)]*\))?)*)\s*(.*)$/s.exec(sel);
  if (root) return root[2] ? `${root[1]} .db ${root[2]}` : root[1];
  const page = /^(?:html|body)(?=$|[\s:.[>])\s*(.*)$/s.exec(sel);
  if (page) return `.db ${page[1]}`.trim();
  // parts of the app stand on the element with .db itself, too
  return `.db ${sel}`;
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
writeFileSync(join(here, 'hub/database.css'), `/* made by tools/scope.mjs from schema-viewer/src/styles; not written by hand */\n${walk(text)}`);
