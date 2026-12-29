/** What the engine says about commands and programs (`vdb_code_..` in backend/db/db.h), and the colours of their text. */
import { Cell, T } from '../wire/messages';
import { quote } from './sql';

export type ProgramKind = 'trigger' | 'function' | 'procedure' | 'script';
export const KINDS: readonly ProgramKind[] = ['trigger', 'function', 'procedure', 'script'];

export interface Parameter {
  readonly name: string;
  readonly mode: string;
  readonly type: string;
}

/** The first lines of a program as fields; which ones there are depends on its kind. */
export interface ProgramHead {
  readonly time?: string;
  readonly events?: readonly string[];
  readonly columns?: readonly string[];
  readonly table?: string;
  readonly each?: string;
  readonly condition?: string | null;
  readonly parameters?: readonly Parameter[];
  readonly returns?: string;
  readonly commands?: number;
}

export interface ProgramInfo {
  readonly kind: ProgramKind;
  readonly name: string;
  readonly database: string;
  readonly table: string | null;
  readonly off: boolean;
  /** A whole CREATE command; of a script only the commands in it. */
  readonly text?: string;
  readonly head?: ProgramHead | null;
}

export interface ChangedProgram extends ProgramInfo {
  readonly state: 'new' | 'changed' | 'gone';
  readonly was?: string | null;
  readonly was_off?: boolean;
}

export interface Place {
  readonly line: number;
  readonly column: number;
  readonly length: number;
}

export interface Fault extends Place {
  readonly message: string;
}

export interface FoundCommand extends Place {
  readonly kind: string;
  readonly name?: string | null;
  readonly goes?: 'vcol' | 'qvcol';
  /** It only looks, so it is run every time. */
  readonly stays?: boolean;
}

export interface Look {
  readonly ok: boolean;
  readonly kind: string | null;
  readonly name: string | null;
  readonly head: ProgramHead | null;
  readonly errors: readonly Fault[];
  readonly commands: readonly FoundCommand[];
  readonly words: readonly (Place & { readonly kind: string })[];
  readonly missing: readonly (Place & { readonly kind: string; readonly name: string })[];
}

/* ---- colours */

export interface Part {
  readonly text: string;
  readonly look: string;
}

/** What goes on over the end of a line: nothing, a comment, a text, a name in quotes. */
export type Carry = 0 | 1 | 2 | 3;

const WORDS = new Set(
  (
    'ADD AFTER ALL ALTER ALWAYS ANALYZE AND ANY AS ASC AUTO_INCREMENT BEFORE BEGIN BETWEEN BREAK BY CALC CALL CASCADE CASE CAST CHECK COLUMN COMMIT CONFLICT CONSTRAINT CONTINUE CREATE CROSS CURRENT_DATE ' +
    'CURRENT_TIMESTAMP DATABASE DECLARE DEFAULT DELETE DESC DESCRIBE DISTINCT DO DROP EACH ELSE ELSEIF ELSIF END ESCAPE EXCEPT EXCEPTION EXISTS EXIT EXPLAIN FALSE FETCH FILTER FOR FOREIGN FROM FULL ' +
    'FUNCTION GRANT GROUP HAVING IF ILIKE IMMEDIATE IN INDEX INNER INOUT INSERT INTERSECT INTO IS JOIN KEY LATERAL LEFT LET LIKE LIMIT LOOP MATERIALIZED MERGE NATURAL NOT NOTHING NOTICE NULL OF OFFSET ON OR ' +
    'ORDER OUT OUTER OVER PARTITION PRIMARY PROCEDURE RAISE RECURSIVE REFERENCES REFRESH RELEASE RENAME REPLACE RETURN RETURNING RETURNS REVOKE RIGHT ROLLBACK ROW ROWS RUN SAVEPOINT SCRIPT SELECT SET SHOW ' +
    'STATEMENT TABLE TEMP TEMPORARY THEN TO TRIGGER TRUE TRUNCATE UNION UNIQUE UPDATE USE USING VALUES VIEW WHEN WHERE WHILE WINDOW WITH'
  ).split(' '),
);
const PARTS = /--.*|\/\*|'|"|\d+(?:\.\d+)?(?:[eE][+-]?\d+)?|[\p{L}_][\p{L}\p{N}_$]*|\s+|./gu;
const LOOKS: Readonly<Record<string, string>> = {
  keyword: 'sql-word', name: 'sql-program', function: 'sql-program', procedure: 'sql-program', table: 'table-name', with: 'table-name',
  type: 'sql-type', variable: 'sql-variable', text: 'sql-text', number: 'sql-number', comment: 'sql-comment',
};
const ENDS = { 1: '*/', 2: "'", 3: '"' } as const;
const CARRIED = ['', 'sql-comment', 'sql-text', ''] as const;

/** Where the part that was carried in, or that begins with a sign, ends; -1: not in this line. */
function endOf(line: string, from: number, carry: 1 | 2 | 3): number {
  const sign = ENDS[carry];
  for (let k = from; ; ) {
    const at = line.indexOf(sign, k);
    if (at < 0) return -1;
    if (carry === 1) return at + 2;
    if (line[at + 1] !== sign) return at + 1;
    k = at + 2; // a doubled quote is a quote in the text
  }
}

/** What is still open behind a line. */
export function carryOver(line: string, carry: Carry): Carry {
  if (!carry && !/['"]|\/\*/.test(line)) return 0;
  return colour(line, carry).carry;
}

/** `kinds`: what the engine says about the words of this line, by their place; `names`: what a word mostly is, for lines it has not seen yet. */
export function colour(line: string, carry: Carry, kinds?: ReadonlyMap<number, string>, names?: ReadonlyMap<string, string>): { parts: Part[]; carry: Carry } {
  const parts: Part[] = [];
  const put = (text: string, look: string): void => {
    const last = parts.at(-1);
    if (last && last.look === look) parts[parts.length - 1] = { text: last.text + text, look };
    else if (text) parts.push({ text, look });
  };
  let at = 0;
  if (carry) {
    const end = endOf(line, 0, carry);
    if (end < 0) return { parts: line ? [{ text: line, look: CARRIED[carry] }] : [], carry };
    put(line.slice(0, end), CARRIED[carry]);
    at = end;
  }
  let before = '';
  PARTS.lastIndex = at;
  for (let m = PARTS.exec(line); m; m = PARTS.exec(line)) {
    const word = m[0];
    const from = m.index;
    if (word === '/*' || word === "'" || word === '"') {
      const open = word === '/*' ? 1 : word === "'" ? 2 : 3;
      const end = endOf(line, from + word.length, open);
      const look = open === 3 ? (LOOKS[kinds?.get(from) ?? ''] ?? '') : CARRIED[open];
      if (end < 0) {
        put(line.slice(from), look);
        return { parts, carry: open };
      }
      put(line.slice(from, end), look);
      PARTS.lastIndex = end;
      before = '"';
      continue;
    }
    let look = '';
    if (word.startsWith('--')) look = 'sql-comment';
    else if (/^\d/.test(word)) look = 'sql-number';
    else if (/^[\p{L}_]/u.test(word)) {
      const own = WORDS.has(word.toUpperCase());
      const said = kinds?.get(from) ?? (before === '.' ? undefined : own ? 'keyword' : names?.get(word.toLowerCase()));
      // the engine calls every word that it does not know in this place a keyword, and price a function, because there is a PRICE()
      const no = said === 'keyword' ? !own : said === 'function' && !/^FUNCTION$/i.test(before) && !/^\s*\(/.test(line.slice(from + word.length));
      if (said !== undefined && !no) look = LOOKS[said] ?? '';
    }
    put(word, look);
    if (word.trim()) before = word;
  }
  return { parts, carry: 0 };
}

/* ---- places: the engine counts characters, a browser counts pairs for some of them */

export const unitsOf = (line: string, characters: number): number => {
  if (!/[\ud800-\udbff]/.test(line)) return characters;
  let k = 0;
  for (const c of line) {
    if (!characters--) break;
    k += c.length;
  }
  return k;
};

/** Beginnings of the lines, to find places quickly. */
export function lineStarts(text: string): number[] {
  const out = [0];
  for (let k = text.indexOf('\n'); k >= 0; k = text.indexOf('\n', k + 1)) out.push(k + 1);
  return out;
}

export function lineAt(starts: readonly number[], at: number): number {
  let a = 0;
  let b = starts.length - 1;
  while (a < b) {
    const m = (a + b + 1) >> 1;
    if (starts[m]! <= at) a = m;
    else b = m - 1;
  }
  return a;
}

/** From and to of a place, as a browser counts. */
export function spanOf(text: string, starts: readonly number[], p: Place): readonly [from: number, to: number] {
  const from0 = starts[p.line - 1] ?? text.length;
  const end = text.indexOf('\n', from0);
  const from = from0 + unitsOf(text.slice(from0, end < 0 ? text.length : end), p.column - 1);
  const rest = text.slice(from, from + 2 * p.length);
  return [from, Math.min(text.length, from + unitsOf(rest, p.length))];
}

/** The text with everything but these parts as blanks, so that every line and column stays where it was. */
export function only(text: string, keep: readonly (readonly [from: number, to: number])[]): string {
  let out = '';
  let at = 0;
  // blanks of the same number of characters: a pair becomes one blank
  const blank = (s: string): string => s.replace(/[^\n]/gu, ' ');
  for (const [from, to] of keep) {
    out += blank(text.slice(at, from)) + text.slice(from, to);
    // each command needs its end; a sign more at the end of a line moves nothing
    out += ';';
    at = to < text.length && text[to] !== '\n' ? to + (/^[\ud800-\udbff]/.test(text.slice(to)) ? 2 : 1) : to;
  }
  return out + blank(text.slice(at));
}

/* ---- differences between two texts */

export interface DiffLine {
  readonly sign: ' ' | '+' | '-';
  readonly was: number | null;
  readonly now: number | null;
  readonly text: string;
}

export function diff(was: string, now: string): DiffLine[] {
  const a = was === '' ? [] : was.split('\n');
  const b = now === '' ? [] : now.split('\n');
  const out: DiffLine[] = [];
  let head = 0;
  while (head < a.length && head < b.length && a[head] === b[head]) head++;
  let ta = a.length;
  let tb = b.length;
  while (ta > head && tb > head && a[ta - 1] === b[tb - 1]) {
    ta--;
    tb--;
  }
  for (let k = 0; k < head; k++) out.push({ sign: ' ', was: k + 1, now: k + 1, text: a[k]! });
  const n = ta - head;
  const m = tb - head;
  if (n * m > 4_000_000) {
    // too much for a table of all pairs: the whole middle counts as changed
    for (let k = head; k < ta; k++) out.push({ sign: '-', was: k + 1, now: null, text: a[k]! });
    for (let k = head; k < tb; k++) out.push({ sign: '+', was: null, now: k + 1, text: b[k]! });
  } else {
    const w = m + 1;
    const same = new Uint32Array((n + 1) * w); // the longest common part of what is behind each pair
    for (let i = n - 1; i >= 0; i--) for (let j = m - 1; j >= 0; j--) same[i * w + j] = a[head + i] === b[head + j] ? same[(i + 1) * w + j + 1]! + 1 : Math.max(same[(i + 1) * w + j]!, same[i * w + j + 1]!);
    let i = 0;
    let j = 0;
    while (i < n || j < m) {
      if (i < n && j < m && a[head + i] === b[head + j]) out.push({ sign: ' ', was: head + ++i, now: head + ++j, text: a[head + i - 1]! });
      else if (i < n && (j >= m || same[(i + 1) * w + j]! >= same[i * w + j + 1]!)) out.push({ sign: '-', was: head + ++i, now: null, text: a[head + i - 1]! });
      else out.push({ sign: '+', was: null, now: head + ++j, text: b[head + j - 1]! });
    }
  }
  for (let k = 0; ta + k < a.length; k++) out.push({ sign: ' ', was: ta + k + 1, now: tb + k + 1, text: a[ta + k]! });
  return out;
}

/* ---- words */

export const eventWords = (h: ProgramHead): string => {
  const all = h.events ?? [];
  return all.map((e) => (e === 'update' && h.columns?.length ? `update of ${h.columns.join(', ')}` : e)).join(' or ');
};

const spaced = (s: string): string => s.replaceAll('_', ' ');

/** "trigger, before update on orders, for each row, always" */
export function headWords(p: ProgramInfo): string {
  const h = p.head;
  const off = p.off ? ', switched off' : '';
  if (!h) return p.kind + off;
  switch (p.kind) {
    case 'trigger':
      return `trigger, ${spaced(h.time ?? '')} ${eventWords(h)} on ${h.table ?? p.table ?? ''}, for each ${h.each ?? 'row'}, ${h.condition ? 'with a condition' : 'always'}${off}`;
    case 'function':
      return `function, ${parameters(h)}${h.returns ? `, returns ${h.returns}` : ''}`;
    case 'procedure':
      return `procedure, ${parameters(h)}`;
    default:
      return `script${h.commands === undefined ? '' : `, ${h.commands} ${h.commands === 1 ? 'command' : 'commands'}`}`;
  }
}

const parameters = (h: ProgramHead): string => {
  const n = h.parameters?.length ?? 0;
  return n ? `${n} ${n === 1 ? 'parameter' : 'parameters'}` : 'no parameters';
};

/** The short word at the right of the list. */
export function sideWords(p: ProgramInfo): string {
  const h = p.head;
  switch (p.kind) {
    case 'trigger':
      return `${p.table ?? h?.table ?? ''}${p.off ? ', off' : ''}`;
    case 'function':
      return h?.returns ?? '';
    case 'procedure':
      return h ? parameters(h) : '';
    default:
      return h?.commands === undefined ? '' : `${h.commands} ${h.commands === 1 ? 'command' : 'commands'}`;
  }
}

/* ---- commands that the app writes */

export const textLiteral = (s: string): string => `'${s.replaceAll("'", "''")}'`;

/** A value as it stands in a command. Only for texts that a run gets, which has no parameters. */
export function literal(v: { readonly value: Cell; readonly type: number }): string {
  if (v.value === null) return 'NULL';
  if (typeof v.value === 'boolean') return v.value ? 'TRUE' : 'FALSE';
  if (typeof v.value === 'bigint' || typeof v.value === 'number') return String(v.value);
  if (v.value instanceof Uint8Array) return `x'${[...v.value].map((b) => b.toString(16).padStart(2, '0')).join('')}'`;
  return v.type === T.DECIMAL ? v.value : textLiteral(v.value);
}

/** A name only gets quotes when it needs them. */
export const nameWord = (s: string): string => (/^[a-z_][a-z0-9_]*$/.test(s) && !WORDS.has(s.toUpperCase()) ? s : quote(s));

/** What stands before the first word of a command. */
const BEFORE = String.raw`^((?:\s|--[^\n]*\n|\/\*[\s\S]*?\*\/)*)`;

/** The text for somebody to write in: OR REPLACE only says how it was stored, and `storing` puts it there again. */
export const bare = (kind: ProgramKind, text: string): string => (kind === 'script' ? text : text.replace(new RegExp(`${BEFORE}CREATE\\s+OR\\s+REPLACE\\s+`, 'i'), '$1CREATE '));

/** The command that stores a program, also when one of this name is there. */
export function storing(kind: ProgramKind, name: string, text: string): string {
  if (kind === 'script') return `CREATE OR REPLACE SCRIPT ${quote(name)} AS ${textLiteral(text)}`;
  return text.replace(new RegExp(`${BEFORE}CREATE\\s+(?!OR\\s)`, 'i'), '$1CREATE OR REPLACE ');
}

export function firstText(kind: ProgramKind, name: string, table: string): string {
  const n = nameWord(name);
  switch (kind) {
    case 'trigger':
      return `CREATE TRIGGER ${n}\nBEFORE UPDATE ON ${nameWord(table)}\nFOR EACH ROW\nBEGIN\n  -- NEW is the row as it will be, OLD as it was\n\nEND;\n`;
    case 'function':
      return `CREATE FUNCTION ${n}(a INT)\nRETURNS INT\nBEGIN\n  RETURN a;\nEND;\n`;
    case 'procedure':
      return `CREATE PROCEDURE ${n}()\nBEGIN\n\nEND;\n`;
    default:
      return '-- commands, one after the other\n';
  }
}
