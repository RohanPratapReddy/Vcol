/** The messages of `backend/utils/app/app.proto` and `backend/utils/socks/vcolnet.proto`. Numbers of fields are never used twice there. */
import { PbReader, PbWriter } from './pb';

/** `Type` of vcolnet.proto; the same numbers are the fields of `Value`. */
export const T = { NONE: 0, BOOL: 1, INT: 2, FLOAT: 3, DECIMAL: 4, DATE: 5, TEXT: 6, BYTES: 7, JSON: 8, MIXED: 9 } as const;
export type ValueType = (typeof T)[keyof typeof T];

export type Cell = null | boolean | number | bigint | string | Uint8Array;

export interface Column {
  readonly type: ValueType;
  readonly values: readonly Cell[];
  /** Only of a column with values of several types: the type of each. */
  readonly types: readonly ValueType[] | null;
}

export interface Batch {
  readonly from: number;
  readonly rows: number;
  readonly columns: readonly Column[];
}

export interface Head {
  readonly names: readonly string[];
  readonly rows: number;
}

export interface Tail {
  readonly changed: number;
  readonly notice: string;
}

export interface Entry {
  readonly path: string;
  readonly folder: boolean;
  readonly size: number;
  readonly mtime: number;
}

export interface Changed {
  readonly file: number;
  readonly tables: readonly { readonly database: string; readonly table: string }[];
  readonly other: boolean;
}

/** One row that was refused, of `vdb_faults` (db/db.h). */
export interface Fault {
  readonly table: string;
  readonly kind: 'not_null' | 'values' | 'shape' | 'check' | 'key' | 'unique' | 'foreign' | 'referenced' | 'type';
  readonly text: string;
  readonly columns?: readonly string[];
  /** The text of the CHECK. */
  readonly test?: string;
  /** The other table of a link. */
  readonly other?: string;
  /** Which of the rows that were brought, from 0. */
  readonly given?: number;
  /** Of the columns of the rule and of the key, as text. */
  readonly values?: Readonly<Record<string, string | null>>;
}

/** Long work that the service still has something to say about. */
export interface Left {
  readonly job: number;
  /** What the page wrote there for itself. */
  readonly note: string;
  /** Another page listens to it. */
  readonly heard: boolean;
}

/** How far a long work is: `look` in bytes, the others in rows. */
export interface Progress {
  readonly phase: 'look' | 'read' | 'add' | 'write';
  readonly done: number;
  /** 0: not known. */
  readonly total: number;
}

export interface Param {
  readonly type: ValueType;
  readonly value: Cell;
}

export type Body =
  | { readonly is: 'welcome'; readonly secret: string; readonly version: string; readonly folders: readonly string[] }
  | { readonly is: 'entries'; readonly entries: readonly Entry[] }
  | { readonly is: 'opened'; readonly file: number }
  | { readonly is: 'head'; readonly head: Head }
  | { readonly is: 'batch'; readonly batch: Batch }
  | { readonly is: 'tail'; readonly tail: Tail }
  | { readonly is: 'fail'; readonly code: number; readonly text: string; readonly rows: string }
  | { readonly is: 'done'; readonly value: number; readonly json: string }
  | { readonly is: 'changed'; readonly changed: Changed }
  | { readonly is: 'progress'; readonly progress: Progress }
  | { readonly is: 'works'; readonly works: readonly Left[] };

export interface Say {
  readonly id: number;
  readonly end: boolean;
  readonly body: Body | null;
}

/** The fields of `Ask`. */
export const ASK = { HELLO: 2, LIST: 3, OPEN: 4, CLOSE: 5, QUERY: 6, PAGE: 7, DROP: 8, CANCEL: 9, DO: 10, LOOK: 11, TAKE: 20, PART: 21, WORK: 22, JOBS: 23, FOLLOW: 24 } as const;
export type AskKind = (typeof ASK)[keyof typeof ASK];

/** `VDB_DO_..` of backend/db/db.h, as far as the page uses them. */
export const DO = {
  USE: 1, VACUUM: 11, VERIFY: 12, STATE: 13, DATABASES: 14, TABLES: 15, RENAME_DB: 17, CODE_LIST: 24, CODE_APPROVE: 25, CODE_PUT: 26, CODE_DROP: 27,
  CODE_LOOK: 30, CODE_SET: 31, CODE_CHANGES: 32, CODE_USES: 33, CODE_ALTER: 34, CODE_IMPORT: 35, CODE_STEP: 37, CODE_TEXT: 40,
} as const;

export type DoNumber = (typeof DO)[keyof typeof DO];

export function encodeAsk(id: number, kind: AskKind, body: PbWriter): Uint8Array<ArrayBuffer> {
  return new PbWriter().uint(1, id).message(kind, body).done();
}

export function encodeValue(p: Param): PbWriter {
  const w = new PbWriter();
  const v = p.value;
  if (v === null) return w;
  switch (typeof v) {
    case 'boolean':
      return w.bool(T.BOOL, v);
    case 'bigint':
      return w.sint(T.INT, v);
    case 'number':
      return p.type === T.INT ? w.sint(T.INT, BigInt(v)) : w.double(T.FLOAT, v);
    case 'string':
      return w.text(p.type, v);
    default:
      return w.bytes(T.BYTES, v);
  }
}

export function decodeSay(bytes: Uint8Array): Say {
  const r = new PbReader(bytes);
  let id = 0;
  let end = false;
  let body: Body | null = null;
  while (r.next()) {
    if (r.field === 1) id = r.number;
    else if (r.field === 2) end = r.bool;
    else if (r.wire === 2) body = decodeBody(r.field, r.message) ?? body;
  }
  return { id, end, body };
}

function decodeBody(field: number, r: PbReader): Body | null {
  switch (field) {
    case 3: {
      let secret = '';
      let version = '';
      const folders: string[] = [];
      while (r.next()) {
        if (r.field === 1) secret = r.text;
        else if (r.field === 2) version = r.text;
        else if (r.field === 3) folders.push(r.text);
      }
      return { is: 'welcome', secret, version, folders };
    }
    case 4: {
      const entries: Entry[] = [];
      while (r.next()) if (r.field === 1) entries.push(decodeEntry(r.message));
      return { is: 'entries', entries };
    }
    case 5: {
      let file = 0;
      while (r.next()) if (r.field === 1) file = r.number;
      return { is: 'opened', file };
    }
    case 6: {
      const names: string[] = [];
      let rows = 0;
      while (r.next()) {
        if (r.field === 1) names.push(r.text);
        else if (r.field === 2) rows = r.number;
      }
      return { is: 'head', head: { names, rows } };
    }
    case 7:
      return { is: 'batch', batch: decodeBatch(r) };
    case 8: {
      let changed = 0;
      let notice = '';
      while (r.next()) {
        if (r.field === 1) changed = r.number;
        else if (r.field === 3) notice = r.text;
      }
      return { is: 'tail', tail: { changed, notice } };
    }
    case 9: {
      let code = 0;
      let text = '';
      let rows = '';
      while (r.next()) {
        if (r.field === 1) code = Number(r.signed);
        else if (r.field === 2) text = r.text;
        else if (r.field === 3) rows = r.text;
      }
      return { is: 'fail', code, text, rows };
    }
    case 10: {
      let value = 0;
      let json = '';
      while (r.next()) {
        if (r.field === 1) value = Number(r.signed);
        else if (r.field === 2) json = r.text;
      }
      return { is: 'done', value, json };
    }
    case 11: {
      let file = 0;
      let other = false;
      const tables: { database: string; table: string }[] = [];
      while (r.next()) {
        if (r.field === 1) file = r.number;
        else if (r.field === 3) other = r.bool;
        else if (r.field === 2) {
          const t = { database: '', table: '' };
          const m = r.message;
          while (m.next()) {
            if (m.field === 1) t.database = m.text;
            else if (m.field === 2) t.table = m.text;
          }
          tables.push(t);
        }
      }
      return { is: 'changed', changed: { file, tables, other } };
    }
    case 20: {
      let phase = '';
      let done = 0;
      let total = 0;
      while (r.next()) {
        if (r.field === 1) phase = r.text;
        else if (r.field === 2) done = r.number;
        else if (r.field === 3) total = r.number;
      }
      return { is: 'progress', progress: { phase: phase as Progress['phase'], done, total } };
    }
    case 21: {
      const works: Left[] = [];
      while (r.next()) {
        if (r.field !== 1) continue;
        let job = 0;
        let note = '';
        let heard = false;
        const m = r.message;
        while (m.next()) {
          if (m.field === 1) job = m.number;
          else if (m.field === 2) note = m.text;
          else if (m.field === 3) heard = m.bool;
        }
        works.push({ job, note, heard });
      }
      return { is: 'works', works };
    }
    default:
      return null; // a newer service may say more than this page knows
  }
}

function decodeEntry(r: PbReader): Entry {
  let path = '';
  let folder = false;
  let size = 0;
  let mtime = 0;
  while (r.next()) {
    if (r.field === 1) path = r.text;
    else if (r.field === 2) folder = r.bool;
    else if (r.field === 3) size = r.number;
    else if (r.field === 4) mtime = Number(r.signed);
  }
  return { path, folder, size, mtime };
}

function decodeBatch(r: PbReader): Batch {
  let rows = 0;
  let from = 0;
  const parts: PbReader[] = [];
  while (r.next()) {
    if (r.field === 1) rows = r.number;
    else if (r.field === 2) parts.push(r.message);
    else if (r.field === 3) from = r.number;
  }
  return { rows, from, columns: parts.map((c) => decodeColumn(c, rows)) };
}

function decodeColumn(r: PbReader, rows: number): Column {
  let type: ValueType = T.NONE;
  let nulls: Uint8Array | null = null;
  let types: ValueType[] | null = null;
  const values: Cell[] = [];
  while (r.next()) {
    if (r.field === 1) type = r.number as ValueType;
    else if (r.field === 2) nulls = r.bytes;
    else if (r.field >= 3 && r.field <= 8) {
      const kind = r.field;
      const list = r.message;
      if (kind === 8) types = [];
      while (list.next()) {
        if (kind === 3 || kind === 4) {
          if (list.wire === 0) values.push(kind === 3 ? list.bool : list.signed);
          else for (const packed = list.message; packed.more; ) {
            packed.packed();
            values.push(kind === 3 ? packed.bool : packed.signed);
          }
        } else if (kind === 5) {
          if (list.wire === 1) values.push(list.double);
          else list.doubles(values as number[]);
        } else if (kind === 6) values.push(list.text);
        else if (kind === 7) values.push(list.bytes);
        else {
          const one = decodeValue(list.message);
          values.push(one.value);
          types!.push(one.type);
        }
      }
    }
  }
  while (values.length < rows) values.push(null); // a column of nulls only comes without values
  if (nulls) for (let k = 0; k < rows; k++) if ((nulls[k >> 3]! >> (k & 7)) & 1) values[k] = null;
  return { type, values, types };
}

function decodeValue(r: PbReader): Param {
  let type: ValueType = T.NONE;
  let value: Cell = null;
  while (r.next()) {
    if (r.field > 8) continue;
    type = r.field as ValueType;
    value = type === T.BOOL ? r.bool : type === T.INT ? r.signed : type === T.FLOAT ? r.double : type === T.BYTES ? r.bytes : r.text;
  }
  return { type, value };
}
