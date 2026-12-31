/** Numbers, sizes and times as every page writes them. */
const whole = new Intl.NumberFormat('en-US', { maximumFractionDigits: 0 });
const one = new Intl.NumberFormat('en-US', { minimumFractionDigits: 1, maximumFractionDigits: 1 });
export const count = (n: number): string => whole.format(n);
export const plural = (n: number, word: string, many = `${word}s`): string => `${count(n)} ${n === 1 ? word : many}`;

/** 1 kB is 1,000 bytes, as the designs and the command line say it. */
export function size(bytes: number): string {
  if (bytes < 1000) return `${bytes} B`;
  if (bytes < 1e6) return `${count(Math.max(1, bytes / 1000))} kB`;
  if (bytes < 1e9) return `${one.format(bytes / 1e6)} MB`;
  return `${one.format(bytes / 1e9)} GB`;
}
export const percent = (part: number, all: number): string => (all ? `${count((100 * part) / all)} %` : '');

const two = (n: number): string => String(n).padStart(2, '0');
export function day(ms: number): string {
  if (!ms) return '';
  const d = new Date(ms);
  return `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())}`;
}
export const clock = (ms: number): string => (ms ? `${two(new Date(ms).getHours())}:${two(new Date(ms).getMinutes())}` : '');
export const moment = (ms: number): string => (ms ? `${day(ms)} ${clock(ms)}` : '');
/** "today, 09:14". */
export const said = (ms: number): string => (!ms ? '' : day(ms) === day(Date.now()) ? `today, ${clock(ms)}` : day(ms));
export function took(ms: number): string {
  const s = Math.round(ms / 1000);
  return s < 1 ? 'less than a second' : s < 90 ? plural(s, 'second') : plural(Math.round(s / 60), 'minute');
}
/** Seconds of sound or film as 1:02:03. */
export function length(ms: number): string {
  const s = Math.floor(ms / 1000);
  const h = Math.floor(s / 3600);
  const rest = `${h ? two(Math.floor(s / 60) % 60) : Math.floor(s / 60)}:${two(s % 60)}`;
  return h ? `${h}:${rest}` : rest;
}

export const sum = (all: readonly number[]): number => all.reduce((a, b) => a + b, 0);
export const byName = (a: { readonly name: string }, b: { readonly name: string }): number => a.name.localeCompare(b.name, 'en', { numeric: true });
export const ending = (name: string): string => (/\.([^./]+)$/.exec(name)?.[1] ?? '').toLowerCase();

/** What a page calls a file, by its name alone. */
export type Kind = 'picture' | 'sound' | 'film' | 'table' | 'text' | 'markdown' | 'document' | 'pdf' | 'slides' | 'sheet' | 'program' | 'packed' | 'vcol' | 'database' | 'other';
const KINDS: readonly (readonly [Kind, string])[] = [
  ['picture', 'jpg jpeg png gif webp bmp avif svg ico tif tiff heic'], ['sound', 'mp3 flac wav ogg oga opus m4a aac wma aiff'], ['film', 'mp4 mkv webm mov avi m4v mpg mpeg wmv ogv'],
  ['table', 'csv tsv tab jsonl ndjson parquet'], ['markdown', 'md markdown'], ['document', 'docx doc odt rtf'], ['pdf', 'pdf'], ['slides', 'pptx ppt odp'], ['sheet', 'xlsx xlsm xls ods'],
  ['program', 'exe dll so sh bat cmd ps1 msi app deb rpm jar'], ['packed', 'zip gz tgz xz zst tzst 7z rar tar bz2'], ['vcol', 'vcol qvcol dvcol'], ['database', 'db db3 sqlite sqlite3'],
  ['text', 'txt log json xml html htm css js ts c h cpp hpp rs go py java kt rb php sql yml yaml toml ini conf cfg tex srt'],
];
const known = new Map(KINDS.flatMap(([k, all]) => all.split(' ').map((e) => [e, k] as const)));
export const kindOf = (name: string): Kind => known.get(ending(name)) ?? 'other';
export const TYPES: Readonly<Record<string, string>> = { jpg: 'image/jpeg', jpeg: 'image/jpeg', png: 'image/png', gif: 'image/gif', webp: 'image/webp', bmp: 'image/bmp', avif: 'image/avif', ico: 'image/x-icon' };

/** The same thing done a little later, and only once. */
export function later(ms: number, f: () => void): () => void {
  let t = 0;
  return () => {
    clearTimeout(t);
    t = window.setTimeout(f, ms);
  };
}
export function copyText(text: string): Promise<void> {
  return navigator.clipboard.writeText(text);
}
export const utf8 = (s: string): Uint8Array => new TextEncoder().encode(s);
export const asText = (b: Uint8Array): string => new TextDecoder().decode(b);
