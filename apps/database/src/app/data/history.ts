import { count, plural } from './format';

/** What was done to a file, of `vcol_history` (utils/history/history.h). Rows are counted from 0 there and from 1 on the screen. */
export interface HistoryState {
  readonly on: boolean;
  readonly exists: boolean;
  /** 0: no limit. */
  readonly most?: number;
  readonly held?: number;
  readonly first?: number;
  readonly last?: number;
  readonly backup?: number | null;
  readonly changed_since_backup?: boolean | null;
}

export interface Piece {
  readonly ops: readonly string[];
  readonly database: string | null;
  readonly table: string | null;
  readonly part: string | null;
  /** Runs like 5-90,97; null: the whole table, or none. */
  readonly rows: string | null;
  readonly columns: string | null;
  readonly version: number | null;
  /** In bits; null: it is still in the log beside the file. */
  readonly place: number | null;
  readonly bits: number | null;
  readonly count: number | null;
}

export interface Happening {
  readonly idx: number;
  /** UTC. */
  readonly at: string;
  readonly ops: readonly string[];
  readonly who: string | null;
  readonly host: string | null;
  readonly how: string | null;
  readonly version: number | null;
  readonly changes: readonly Piece[];
}

/** What the person chooses above the list. */
export interface HistoryFilter {
  readonly table: string;
  /** A kind of `vcol_history`, '' or 'moved': also what only moved in the file. */
  readonly kind: string;
  readonly who: string;
  /** So many days back, 1: since midnight; 0: always. */
  readonly days: number;
}

export const EVERYTHING: HistoryFilter = { table: '', kind: '', who: '', days: 0 };

export const HISTORY_KINDS: readonly (readonly [string, string])[] = [
  ['', 'every change'],
  ['update', 'changed'],
  ['append', 'added'],
  ['delete', 'deleted'],
  ['create', 'new table'],
  ['drop', 'table deleted'],
  ['rename', 'renamed'],
  ['columns', 'columns'],
  ['rules', 'rules'],
  ['import', 'imported'],
  ['backup', 'backed up'],
  ['unknown', 'not known'],
  ['moved', 'also moved in the file'],
];

export const HISTORY_DAYS: readonly (readonly [number, string])[] = [
  [0, 'at any time'],
  [1, 'today'],
  [7, 'in the last 7 days'],
  [30, 'in the last 30 days'],
  [365, 'in the last year'],
];

export const timeOf = (h: Happening): number => Date.parse(`${h.at.replace(' ', 'T')}Z`);

/** As the engine reads it. */
export const utc = (ms: number): string => new Date(ms).toISOString().replace('T', ' ').replace('Z', '');

export function options(f: HistoryFilter, now = Date.now()): Record<string, string | boolean> {
  return {
    ...(f.table ? { table: f.table } : {}),
    ...(f.kind && f.kind !== 'moved' ? { kind: f.kind } : {}),
    ...(f.who ? { who: f.who } : {}),
    ...(f.days ? { from: utc(new Date(now).setHours(0, 0, 0, 0) - (f.days - 1) * 86_400_000) } : {}),
    ...(f.kind === 'moved' ? {} : { without_cleanup: true }),
  };
}

const WORDS: readonly (readonly [string, string])[] = [
  ['create', 'new table'],
  ['drop', 'table deleted'],
  ['rename', 'renamed'],
  ['columns', 'columns'],
  ['update', 'changed'],
  ['append', 'added'],
  ['write', 'added'],
  ['delete', 'deleted'],
  ['rules', 'rule'],
  ['version', 'version'],
];

export function what(ops: readonly string[]): string {
  if (ops.includes('unknown')) return 'not known';
  if (ops.includes('backup')) return 'backed up';
  if (ops.includes('import')) return 'imported';
  const some = [...new Set(WORDS.filter(([op]) => ops.includes(op)).map(([, word]) => word))];
  if (some.length) return some.join(', ');
  return ops.includes('move') || ops.includes('rewrite') ? 'moved in the file' : '';
}

/** The first entry: all that was there, none of it a change. */
export const begins = (h: Happening): boolean => h.how === 'switched on' && !h.ops.includes('unknown');

/** A new row that keeps a version is written down twice: as the row, and as what the version needs to know. */
export function pieces(h: Happening): readonly Piece[] {
  return h.changes.filter((c) => !(c.version && c.ops.includes('append') && !c.columns && h.changes.some((x) => x !== c && x.table === c.table && x.database === c.database && x.ops.includes('append') && x.columns)));
}

export function tablesOf(h: Happening): readonly string[] {
  return [...new Set(h.changes.map((c) => c.table).filter((t): t is string => !!t))];
}

/** Names with a comma or a quote stand in quotes. */
export function columnNames(list: string | null): string[] {
  return [...(list ?? '').matchAll(/"((?:[^"\\]|\\.)*)"|[^,]+/g)].map((m) => (m[1] === undefined ? m[0] : (JSON.parse(m[0]) as string)));
}

export function touched(h: Happening): string {
  if (begins(h)) return 'the history was turned on';
  if (h.ops.includes('unknown')) return 'changed without a note';
  if (h.ops.includes('backup')) return 'the whole file';
  const all = pieces(h);
  if (tablesOf(h).length > 1) return plural(tablesOf(h).length, 'table');
  const rows = all.reduce((n, c) => n + (c.rows ? (c.count ?? 0) : 0), 0);
  if (!rows) return all.some((c) => c.ops.includes('update') || c.ops.includes('append')) ? 'many rows' : '';
  const names = [...new Set(all.filter((c) => c.ops.includes('update')).flatMap((c) => columnNames(c.columns)))];
  const some = names.length > 4 ? `${names.slice(0, 3).join(', ')} and ${names.length - 3} more` : names.join(', ');
  return plural(rows, 'row') + (some ? `: ${some}` : '');
}

/** 5-90,97 becomes: rows 6 to 91, 98 */
export function rowsText(runs: string | null): string {
  if (!runs) return '';
  const all = runs.split(',');
  const one = (s: string): string => count(Number(s) + 1);
  const some = all.slice(0, 12).map((r) => {
    const [a = '', b] = r.split('-');
    return b === undefined || b === a ? one(a) : `${one(a)} to ${one(b)}`;
  });
  const more = all.length - some.length;
  return `${all.length === 1 && !some[0]?.includes(' to ') ? 'row' : 'rows'} ${some.join(', ')}${more ? ` and ${count(more)} more places` : ''}`;
}

export function placeText(c: Piece): string {
  if (c.bits === null) return '';
  const long = plural(Math.ceil(c.bits / 8), 'byte');
  return c.place === null ? `in the log, ${long}` : `byte ${count(Math.floor(c.place / 8))}, ${long}`;
}

/** A computer can be named like an address, and addresses are never shown. */
export function hostText(host: string | null): string {
  if (!host) return '';
  return /(^|\D)\d{1,3}([.-]\d{1,3}){3}(\D|$)/.test(host) || (host.match(/:/g)?.length ?? 0) > 1 ? 'hidden' : host;
}

/** A key is known by its fingerprint; the own ones have names. */
export function whoText(who: string | null, own: readonly { readonly name: string; readonly fingerprint: string }[]): string {
  if (!who) return '';
  if (who.startsWith('account:')) return who.slice(8);
  if (!who.startsWith('key:')) return who;
  const print = who.slice(4);
  return `key: ${own.find((k) => k.fingerprint === print)?.name ?? print.slice(0, 8)}`;
}

/** The table that this change can be taken back in; null: it kept no old values, or belongs to several tables. */
export function versionOf(h: Happening): { readonly database: string; readonly table: string; readonly version: number } | null {
  if (h.ops.includes('move')) return null;
  const all = h.changes.filter((c) => c.version && c.table);
  const c = all[0];
  if (!c || all.some((x) => x.table !== c.table || x.database !== c.database)) return null;
  return { database: c.database ?? '', table: c.table!, version: Math.min(...all.map((x) => x.version!)) };
}
