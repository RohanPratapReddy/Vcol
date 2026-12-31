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

/** 0 off, 1 is being connected, 2 connected, 3 broken and tried again, 4 refused, 5 its key needs the password. */
export const SERVER = { OFF: 0, COMES: 1, READY: 2, LOST: 3, REFUSED: 4, LOCKED: 5 } as const;

/** A server as the service tells of it: never a path of a key, and no address that is a number. */
export interface FarServer {
  readonly no: number;
  readonly name: string;
  readonly address: string;
  readonly hidden: boolean;
  /** The name of the own key, and what the service calls it. */
  readonly key: string;
  readonly keyId: string;
  /** What both sides know, while there is a connection. 2: files can be saved there; 3: the history can be seen. */
  readonly version: number;
  readonly state: number;
  readonly rights: string;
  readonly text: string;
  readonly used: number;
  /** Milliseconds until the next attempt. */
  readonly retry: number;
}

/** An own key. Without its password the service cannot tell the fingerprint. */
export interface OwnKey {
  readonly id: string;
  readonly name: string;
  readonly fingerprint: string;
  readonly locked: boolean;
  readonly folder: string;
}

/** How far a long work is: `look`, `send` and `fetch` in bytes, the others in rows; `wait`: for a connection. */
export interface Progress {
  readonly phase: 'look' | 'send' | 'fetch' | 'read' | 'add' | 'write' | 'wait';
  readonly done: number;
  /** 0: not known. */
  readonly total: number;
}

export interface Param {
  readonly type: ValueType;
  readonly value: Cell;
}

/** Who has signed in to the service, when it has users of its own. */
export interface Me {
  readonly user: number;
  readonly name: string;
  /** Nothing else is answered before the password is another one. */
  readonly mustChange: boolean;
  /** May change the users, which is all power there is. */
  readonly manage: boolean;
}

export type Body =
  | { readonly is: 'welcome'; readonly secret: string; readonly version: string; readonly folders: readonly string[]; readonly signIn: boolean; readonly providers: readonly string[] }
  | { readonly is: 'signed-in'; readonly me: Me }
  | { readonly is: 'signed-out'; readonly text: string }
  | { readonly is: 'provider'; readonly url: string }
  | { readonly is: 'entries'; readonly entries: readonly Entry[] }
  | { readonly is: 'opened'; readonly file: number }
  | { readonly is: 'head'; readonly head: Head }
  | { readonly is: 'batch'; readonly batch: Batch }
  | { readonly is: 'tail'; readonly tail: Tail }
  | { readonly is: 'fail'; readonly code: number; readonly text: string; readonly rows: string; readonly cut: number }
  | { readonly is: 'done'; readonly value: number; readonly json: string }
  | { readonly is: 'changed'; readonly changed: Changed }
  | { readonly is: 'progress'; readonly progress: Progress }
  | { readonly is: 'bytes'; readonly size: number; readonly data: Uint8Array }
  | { readonly is: 'works'; readonly works: readonly Left[] }
  | { readonly is: 'servers'; readonly servers: readonly FarServer[]; readonly keys: readonly OwnKey[]; readonly all: boolean };

export interface Say {
  readonly id: number;
  readonly end: boolean;
  readonly body: Body | null;
}

/** The fields of `Ask`. */
export const ASK = { AUTOSAVE: 32, HELLO: 2, LIST: 3, OPEN: 4, CLOSE: 5, QUERY: 6, PAGE: 7, DROP: 8, CANCEL: 9, DO: 10, LOOK: 11, LOGIN: 12, PASSWORD: 13, LOGOUT: 14, OAUTH_START: 15, OAUTH_WAIT: 16, USERS: 17, USER_SET: 18, USER_REMOVE: 19, TAKE: 20, PART: 21, WORK: 22, JOBS: 23, FOLLOW: 24, SERVERS: 25, SERVER: 26, HISTORY: 29, NODE: 31, LAST: 39, VIEW: 33, LINK: 34, EXTERN: 35, USE: 36, TERM: 37, SEARCH: 38 } as const;
export type AskKind = (typeof ASK)[keyof typeof ASK];

/** What a cluster of files is told about another file (app.proto, Node). */
export const NODE = { JOIN: 1, COPY: 2, NO_COPY: 3, MOVED: 4, PLACES: 5 } as const;

/** `VDB_DO_..` of backend/db/db.h, as far as the page uses them. */
export const DO = {
  USE: 1, VACUUM: 11, VERIFY: 12, STATE: 13, DATABASES: 14, TABLES: 15, RENAME_DB: 17, CODE_LIST: 24, CODE_APPROVE: 25, CODE_PUT: 26, CODE_DROP: 27, LOGIN: 29,
  CODE_LOOK: 30, CODE_SET: 31, CODE_CHANGES: 32, CODE_USES: 33, CODE_ALTER: 34, CODE_IMPORT: 35, CODE_STEP: 37, CODE_RIGHTS: 38, CODE_TEXT: 40,
} as const;

export type DoNumber = (typeof DO)[keyof typeof DO];

/** quiet: the page asks by itself, nobody did anything. */
export function encodeAsk(id: number, kind: AskKind, body: PbWriter, quiet = false): Uint8Array<ArrayBuffer> {
  const w = new PbWriter().uint(1, id).message(kind, body);
  return (quiet ? w.bool(30, true) : w).done();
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
      let signIn = false;
      const providers: string[] = [];
      while (r.next()) {
        if (r.field === 1) secret = r.text;
        else if (r.field === 2) version = r.text;
        else if (r.field === 3) folders.push(r.text);
        else if (r.field === 4) signIn = r.bool;
        else if (r.field === 5) providers.push(r.text);
      }
      return { is: 'welcome', secret, version, folders, signIn, providers };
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
      let cut = 0;
      while (r.next()) {
        if (r.field === 1) code = Number(r.signed);
        else if (r.field === 2) text = r.text;
        else if (r.field === 3) rows = r.text;
        else if (r.field === 4) cut = r.number;
      }
      return { is: 'fail', code, text, rows, cut };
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
    case 12: {
      const me = { user: 0, name: '', mustChange: false, manage: false };
      while (r.next()) {
        if (r.field === 1) me.user = r.number;
        else if (r.field === 2) me.name = r.text;
        else if (r.field === 4) me.mustChange = r.bool;
        else if (r.field === 5) me.manage = r.bool;
      }
      return { is: 'signed-in', me };
    }
    case 13:
    case 14: {
      let text = '';
      while (r.next()) if (r.field === 1) text = r.text;
      return field === 13 ? { is: 'signed-out', text } : { is: 'provider', url: text };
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
    case 22: {
      const servers: FarServer[] = [];
      const keys: OwnKey[] = [];
      let all = false;
      while (r.next()) {
        if (r.field === 1) servers.push(decodeServer(r.message));
        else if (r.field === 2) keys.push(decodeKey(r.message));
        else if (r.field === 3) all = r.bool;
      }
      return { is: 'servers', servers, keys, all };
    }
    case 23: {
      let size = 0;
      let data: Uint8Array = new Uint8Array();
      while (r.next()) {
        if (r.field === 2) size = r.number;
        else if (r.field === 3) data = r.bytes;
      }
      return { is: 'bytes', size, data };
    }
    default:
      return null; // a newer service may say more than this page knows
  }
}

function decodeServer(r: PbReader): FarServer {
  const s = { no: 0, name: '', address: '', hidden: false, key: '', keyId: '', state: 0, rights: '', text: '', used: 0, retry: 0, version: 0 };
  while (r.next()) {
    if (r.field === 1) s.no = r.number;
    else if (r.field === 2) s.name = r.text;
    else if (r.field === 3) s.address = r.text;
    else if (r.field === 4) s.hidden = r.bool;
    else if (r.field === 5) s.key = r.text;
    else if (r.field === 6) s.state = r.number;
    else if (r.field === 7) s.rights = r.text;
    else if (r.field === 8) s.text = r.text;
    else if (r.field === 9) s.used = Number(r.signed);
    else if (r.field === 10) s.retry = r.number;
    else if (r.field === 12) s.keyId = r.text;
    else if (r.field === 14) s.version = r.number;
  }
  return s;
}

function decodeKey(r: PbReader): OwnKey {
  const k = { id: '', name: '', fingerprint: '', locked: false, folder: '' };
  while (r.next()) {
    if (r.field === 1) k.id = r.text;
    else if (r.field === 2) k.name = r.text;
    else if (r.field === 3) k.fingerprint = r.text;
    else if (r.field === 4) k.locked = r.bool;
    else if (r.field === 5) k.folder = r.text;
  }
  return k;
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
