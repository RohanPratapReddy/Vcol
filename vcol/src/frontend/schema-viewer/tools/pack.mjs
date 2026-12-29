// Packs the built pages into a C header, so that they are inside the program and `vcol app` serves them: vcol/src/backend/utils/app/pages.h. It is made anew with every `npm run build` and never committed.
import { readFileSync, readdirSync, renameSync, writeFileSync } from 'node:fs';
import { dirname, extname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { gzipSync } from 'node:zlib';

const here = join(dirname(fileURLToPath(import.meta.url)), '..');
const dist = join(here, 'dist/schema-viewer');
const out = process.argv[2] ?? join(here, '../../backend/utils/app/pages.h');
const TYPES = {
  '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8', '.txt': 'text/plain; charset=utf-8',
  '.svg': 'image/svg+xml', '.woff2': 'font/woff2',
};

const pages = readdirSync(join(dist, 'browser'), { recursive: true, withFileTypes: true })
  .filter((e) => e.isFile())
  .map((e) => join(e.parentPath, e.name))
  .map((file) => ({ file, path: file.slice(join(dist, 'browser').length).replaceAll('\\', '/') }));
pages.push({ file: join(dist, '3rdpartylicenses.txt'), path: '/licenses.txt' });
pages.sort((a, b) => (a.path < b.path ? -1 : 1));
if (!pages.some((p) => p.path === '/index.html')) throw new Error('no index.html: ng build comes first');

let c = '/* pages.h: the pages of the database app, made by vcol/src/frontend/schema-viewer/tools/pack.mjs. Not written by hand, not committed */\n';
const lines = [];
let all = 0;
for (const [k, p] of pages.entries()) {
  const type = TYPES[extname(p.file)];
  if (!type) throw new Error(`${p.path}: of what kind is this file?`);
  const plain = readFileSync(p.file);
  const packed = gzipSync(plain, { level: 9 });
  const gz = packed.length < plain.length * 0.95;
  const bytes = gz ? packed : plain;
  all += bytes.length;
  c += `static const uint8_t wap_p${k}[] = {`;
  for (let i = 0; i < bytes.length; i += 64) c += `\n${bytes.subarray(i, i + 64).join(',')},`;
  c += '\n};\n';
  lines.push(`    {${JSON.stringify(p.path === '/index.html' ? '/' : p.path)}, ${JSON.stringify(type)}, wap_p${k}, ${bytes.length}, ${gz ? 1 : 0}},`);
}
c += `#define WAP_NPAGES ${pages.length}\nstatic const WapPage wap_pages[WAP_NPAGES] = {\n${lines.join('\n')}\n};\n`;
writeFileSync(`${out}.new`, c);
renameSync(`${out}.new`, out);
console.log(`${pages.length} pages, ${Math.round(all / 1024)} kB, for vcol app: ${out}`);
