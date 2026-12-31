// Packs the built apps into one C header, so that they are inside the program and `vcol app` serves them: vcol/src/backend/utils/app/apps.h.
// What several apps have in common (fonts, signs) is in it once. Made anew with every `npm run build`, never committed.
import { createHash } from 'node:crypto';
import { existsSync, readFileSync, readdirSync, renameSync, writeFileSync } from 'node:fs';
import { extname, join } from 'node:path';
import { gzipSync } from 'node:zlib';
import { APPS } from './apps.mjs';

const here = join(import.meta.dirname, '..');
const out = process.argv[2] ?? join(here, '../backend/utils/app/apps.h');
const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8', '.txt': 'text/plain; charset=utf-8', '.svg': 'image/svg+xml', '.woff2': 'font/woff2' };

let c = '/* apps.h: the pages of the apps, made by vcol/src/frontend/tools/pack.mjs. Not written by hand, not committed */\n';
const blobs = new Map();
let all = 0;
const sets = [];
for (const [app, of] of Object.entries(APPS)) {
  const dist = join(here, 'dist', app);
  if (!existsSync(join(dist, 'browser/index.html'))) throw new Error(`${app} is not built: npm run build comes first`);
  const pages = readdirSync(join(dist, 'browser'), { recursive: true, withFileTypes: true }).filter((e) => e.isFile()).map((e) => join(e.parentPath, e.name)).map((file) => ({ file, path: file.slice(join(dist, 'browser').length).replaceAll('\\', '/') }));
  pages.push({ file: join(dist, '3rdpartylicenses.txt'), path: '/licenses.txt' });
  pages.sort((a, b) => (a.path < b.path ? -1 : 1));
  const lines = pages.map((p) => {
    const type = TYPES[extname(p.file)];
    if (!type) throw new Error(`${p.path}: of what kind is this file?`);
    const plain = readFileSync(p.file);
    const sum = createHash('sha256').update(plain).digest('hex');
    let b = blobs.get(sum);
    if (!b) {
      const packed = gzipSync(plain, { level: 9 });
      const gz = packed.length < plain.length * 0.95;
      const bytes = gz ? packed : plain;
      b = { name: `wap_a${blobs.size}`, n: bytes.length, gz };
      blobs.set(sum, b);
      all += bytes.length;
      c += `static const uint8_t ${b.name}[] = {`;
      for (let i = 0; i < bytes.length; i += 64) c += `\n${bytes.subarray(i, i + 64).join(',')},`;
      c += '\n};\n';
    }
    return `    {${JSON.stringify(p.path === '/index.html' ? '/' : p.path)}, ${JSON.stringify(type)}, ${b.name}, ${b.n}, ${b.gz ? 1 : 0}},`;
  });
  sets.push(`    {${JSON.stringify(of)}, wap_of_${app}, ${lines.length}},`);
  c += `static const WapPage wap_of_${app}[] = {\n${lines.join('\n')}\n};\n`;
}
c += `static const WapApp wap_apps[] = {\n${sets.join('\n')}\n};\n#define WAP_NAPPS ${sets.length}\n`;
writeFileSync(`${out}.new`, c);
renameSync(`${out}.new`, out);
console.log(`${sets.length} apps, ${Math.round(all / 1024)} kB, for vcol app: ${out}`);
