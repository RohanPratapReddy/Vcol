/* index.d.ts: the types of index.js for TypeScript. The enums are objects that tsport.c makes; their numbers stand in the headers of C, so none is written here.
 * Where a call is there as name() and nameSync(), the first gives a promise and leaves the thread free, the second waits. */

/** A comparison of Table.filter. */
export enum Op { Eq, Ne, Lt, Le, Gt, Ge, Between, IsNull, IsNotNull, Prefix }
/** What a Writer does with its rows. */
export enum WriteMode { New, Append, Upsert, Update, Delete }
/** When changes of key commands are written. Each: every command is a commit; Always: answers come after their commit; EverySec: a crash takes the last second; No: by flush and close. */
export enum KeySync { Each, Always, EverySec, No }
export enum ErrorCode { Argument, NotFound, Exists, Permission, IO, Busy, Full, Corrupt, Schema, Data, Limit, Conflict, Fenced, Unsupported, Other }
/** The bits of capabilities(). */
export enum Capability { Zstd, Lzma, Gsrvq, TimeTree, Url, Fec, Ed25519, AppendColumns, Arrow, VirtualIO, SimdX86, Text, Jpeg }

export class VcolError extends Error {
  readonly code: ErrorCode;
  /** The name of the code in C, such as "corrupt". */
  readonly kind: string;
  /** The answer of a document command, which is there after an error too. */
  readonly reply?: string;
  /** Another program holds the lock, or too much data of other calls is waiting in memory: the same call may work later. */
  readonly busy: boolean;
  /** Another writer changed the same rows: begin again. */
  readonly conflict: boolean;
}
/** An answer to a key command that begins with -, such as WRONGTYPE. */
export class KeyError extends Error {}

/* ---- columns */

export type NumberArray = Int8Array | Int16Array | Int32Array | BigInt64Array | Uint8Array | Uint16Array | Uint32Array | BigUint64Array | Float32Array | Float64Array;
export type Element = 'i8' | 'i16' | 'i32' | 'i64' | 'u8' | 'u16' | 'u32' | 'u64' | 'f16' | 'f32' | 'f64' | 'bool';
export type DateUnit = 'Y' | 'M' | 'W' | 'D' | 'h' | 'm' | 's' | 'ms' | 'us' | 'ns';
export type ColumnKind = 'number' | 'datetime' | 'decimal' | 'char' | 'labels' | 'text' | 'json' | 'table' | 'file' | 'array' | 'clips' | 'struct' | 'enum' | 'complex' | 'fraction' | 'bytes';
export interface ArrayValue { shape: number[]; values: NumberArray }
/** What Column.get gives; null for a null. bigint: i64, u64 and datetime (in units of the column). */
export type Cell = number | boolean | bigint | string | Uint8Array | ArrayValue | { video: ArrayValue; audio: ArrayValue } | JsonValue;
export type JsonValue = null | boolean | number | string | JsonValue[] | { [key: string]: JsonValue };

/** One column of a batch as typed arrays. It can be written again as it is. */
export class Column implements Iterable<Cell> {
  private constructor();
  readonly name: string;
  readonly kind: ColumnKind;
  readonly rows: number;
  readonly length: number;
  /** The type in the file, see TableColumn.type. */
  readonly dtype: number;
  /** A byte for each row, 0: null. null: no nulls. */
  readonly valid: Uint8Array | null;
  /** Numbers, dates, decimals without the point, code points, numbers of labels, or the elements of all arrays back to back. */
  readonly values?: NumberArray;
  readonly element?: Element;
  /** Texts, documents, files: value r is data[offsets[r] .. offsets[r + 1]). Of labels: their names. */
  readonly data?: Uint8Array;
  readonly offsets?: Float64Array;
  /** Files: numbers for formatName. */
  readonly formats?: Uint8Array;
  /** Datetime: 0 to 9 for Y, M, W, D, h, m, s, ms, us, ns. */
  readonly unit?: number;
  readonly places?: number;
  readonly dimensions?: number;
  /** Arrays: one shape for all rows, or `dimensions` numbers for each row in shapes. */
  readonly shape?: Uint32Array;
  readonly shapes?: Uint32Array;
  readonly video?: Column;
  readonly audio?: Column;
  isNull(row: number): boolean;
  get(row: number): Cell;
  bytes(row: number): Uint8Array | null;
  text(row: number): string | null;
  date(row: number): Date | null;
  toArray(): Cell[];
  [Symbol.iterator](): IterableIterator<Cell>;
}

type Maybe<T> = ArrayLike<T | null | undefined>;
/** A column with its kind said. */
export type ColumnSpec =
  | { kind: Exclude<Element, 'f16' | 'bool'>; values: Maybe<number | bigint>; valid?: Uint8Array }
  | { kind: 'bool'; values: Maybe<boolean> | Uint8Array; valid?: Uint8Array }
  /** unit: "ms" for Date values, "us" for a BigInt64Array, if it is not said. */
  | { kind: 'datetime'; values: Maybe<Date | number | bigint>; unit?: DateUnit; valid?: Uint8Array }
  /** Texts such as "12.50", or bigints without the point. places: 2 if it is not said. */
  | { kind: 'decimal'; values: Maybe<string | number | bigint>; places?: number; valid?: Uint8Array }
  | { kind: 'char'; values: Maybe<string | number>; valid?: Uint8Array }
  /** levels: the labels in their order; left out: in the order in which they come. */
  | { kind: 'labels'; values: Maybe<string | number>; levels?: string[]; ordered?: boolean; valid?: Uint8Array }
  | { kind: 'text' | 'url' | 'email' | 'phone'; values: Maybe<string | Uint8Array> }
  /** raw: the values are JSON texts already. mode 0: as text, 1: a column for each path, 2: found by `key`. types: types of paths. */
  | { kind: 'json'; values: Maybe<unknown>; raw?: boolean; mode?: 0 | 1 | 2; key?: string; types?: string | object }
  | { kind: 'yaml'; values: Maybe<string>; mode?: 0 | 1 | 2; key?: string; types?: string | object; losslessYaml?: boolean }
  /** Small tables as lists of objects. */
  | { kind: 'table'; values: Maybe<unknown>; raw?: boolean; types?: string | object }
  | { kind: 'file'; values: Maybe<Uint8Array>; media?: 'image' | 'audio' | 'video' | 'vcol' }
  | ({ kind: 'array'; media?: 'image' | 'video' | 'audio' | 'vector' | 'matrix' | 'tensor'; valid?: Uint8Array } & ArraySpec)
  | { kind: 'clips'; video: ArraySpec; audio: ArraySpec; fps?: number; sampleRate?: number; valid?: Uint8Array }
  /** Objects. fields: left out: from the values (number: f8, bigint: i8, boolean, string, Date, Uint8Array, object). called: the name of the type. raw: the values are JSON texts already. */
  | { kind: 'struct'; values: Maybe<object | string>; fields?: Fields; called?: string; raw?: boolean }
  /** Only these names may be there, also later (but with newNames). Values are names, or their numbers. */
  | { kind: 'enum'; values: Maybe<string | number | bigint>; names: string[]; numbers?: number[]; withdrawn?: string[] }
  /** Numbers back to back, re im re im .., or pairs. of: 'f8' if it is not said. With shape or dims re and im are arrays. */
  | { kind: 'complex'; values: Float64Array | Float32Array; valid?: Uint8Array }
  | { kind: 'complex'; values: Maybe<Complex | [number, number] | number>; of?: string; shape?: number[]; dims?: number }
  | { kind: 'fraction'; values: Maybe<string | number | bigint | [number | bigint, number | bigint]>; of?: 'u1' | 'u2' | 'u4' | 'u8' }
  /** size: every row has as many. */
  | { kind: 'bytes'; values: Maybe<Uint8Array>; size?: number };
/** A type in a struct: as in TableColumn.type and .form ("f8" has 8 bytes). */
export type FieldType = { type: string; unit?: DateUnit; places?: number; nullable?: boolean } & Form;
export type Fields = Record<string, string | FieldType> | Array<FieldType & { name: string }>;
/** What a type consists of. */
export interface Form { fields?: Fields; called?: string; names?: string[]; numbers?: number[]; withdrawn?: string[]; size?: number; of?: string; shape?: number[]; dims?: number }
export interface Complex { re: number | JsonValue; im: number | JsonValue }
/** Arrays back to back: with one shape for all rows, or with `dimensions` numbers for each row in shapes (zeros, and no values, for a null). */
export type ArraySpec = { values: NumberArray; element?: Element; maxRmse?: number; similarity?: number } & ({ shape: ArrayLike<number> } | { shapes: ArrayLike<number>; dimensions: number });
/** What can be written. An array gets its kind from its first value: string: text, number: f64, bigint: i64, boolean: bool, Date: datetime in ms, object: json. Whole numbers
 *  of JavaScript cannot be told from others, so they need a typed array or {kind: "i32", values}. */
export type ColumnInput = Column | ColumnSpec | NumberArray | Maybe<string> | Maybe<number> | Maybe<bigint> | Maybe<boolean> | Maybe<Date> | Maybe<Uint8Array> | Maybe<object>;
export type Columns = Record<string, ColumnInput> | Array<Column | (ColumnSpec & { name: string })>;
export type Rows = Iterable<number | bigint> | BigUint64Array;
export type RowNumbers = Float64Array;

/* ---- tables */

export interface TableColumn { name: string; type: string; /** Of structs, enums, bytes, complex numbers and fractions. */ form?: Form; dtype: number; group: number; segments: number; width: number; nulls: number; hashDirectory: boolean; timeTree: boolean }
export interface TableStats { fileBytes: number; logicalBytes: number; rows: number; fecBytes: number; columns: number; segments: number; groups: number; container: boolean; fec: boolean }
/** The name of a column or its number; or a part: "place.x", "z.re", "price.num". */
export type ColumnRef = string | number;
export type TestOp = Op | '=' | '==' | '!=' | '<>' | '<' | '<=' | '>' | '>=' | 'between' | 'null' | 'not null' | 'prefix';
export type TestValue = string | number | bigint | boolean | Date | Uint8Array;
export type Test = [column: ColumnRef, op: TestOp, value?: TestValue, value2?: TestValue] | { column: ColumnRef; op: TestOp; value?: TestValue; value2?: TestValue };
export interface ReadOptions { columns?: ColumnRef[]; start?: number; count?: number; /** Instead of start and count. */ ranges?: Array<[start: number, count: number] | { start: number; count: number }>; /** 0: as many as useful. */ threads?: number }
export interface ScanOptions {
  columns?: ColumnRef[]; start?: number; /** 0: to the last row. */ count?: number;
  /** 0: 65536. */ batchRows?: number; /** 0: no limit. */ batchBytes?: number;
  where?: Test[]; /** One test is enough. */ any?: boolean; threads?: number;
}
export interface DumpOptions { columns?: ColumnRef[]; rows?: Rows; limit?: number; rowId?: boolean; /** CSV: a text that a spreadsheet would run as a formula gets a ' in front. */ escape?: boolean }
export interface SafeOptions {
  /** Files with public keys, one of which must have signed the file: inside it (signInside), or in path + ".sig". */
  keys?: string[];
  /** The name that must be signed inside. */ file?: string;
  /** The lowest signed version. */ minVersion?: number;
  /** 32 bytes: the file is encrypted with them (seal). */ secret?: Uint8Array;
  /** A file with hashes is not read whole: every group of rows is checked when it is read. */ parts?: boolean;
  noNaN?: boolean;
  /** Files NAME.pub or NAME.key, one of which must have sealed the file; a private one also opens what is hidden or encrypted for it. */ sealKeys?: string[];
  /** The password of the seal, or that of the private keys. */ sealPassword?: string;
  /** The lookup file (*.ptn.lku) of the sealed set that the file belongs to. */ sealSet?: string;
  /** A file without a seal is refused. */ needSeal?: boolean;
  /** The lowest number of a seal. */ minSeal?: number;
  /** Whoever sealed the file is trusted with what is in it: other files than safe ones are taken too (with changes, of a database, of an archive). Rust compares every byte with the seal, C decodes it. */
  trustSealed?: boolean;
}
export interface Batch { columns: Record<string, Column>; /** Their numbers in the table. */ rows: RowNumbers }

export class Table {
  private constructor();
  static open(path: string, options?: { version?: number }): Promise<Table>;
  static openSync(path: string, options?: { version?: number }): Table;
  /** Compressed tables, tables with old versions, documents: openSafe refuses them unless the program vcol of the same version is named here. It unpacks them in a process of its own that can do
   * nothing but send bytes back (Linux), and what comes back is checked like any other file. null: the one that VCOL_BOX in the environment names, or none. */
  static boxProgram(path?: string | null): void;
  /** A file from anyone, written with {safe: true}: every byte and value is checked before the first one is used. */
  static openSafe(path: string, options?: SafeOptions): Promise<SafeTable>;
  static openSafeSync(path: string, options?: SafeOptions): SafeTable;
  /** An encrypted file of our own; nothing decrypted goes to the disk. For files from others: openSafe. */
  static openSealed(path: string, secret: Uint8Array): Promise<Table>;
  static openSealedSync(path: string, secret: Uint8Array): Table;
  readonly rows: number;
  readonly length: number;
  /** The version this handle shows, 0: the table as it is now. */
  readonly version: number;
  readonly names: string[];
  readonly schema: TableColumn[];
  columnIndex(column: ColumnRef): number;
  read(options?: ReadOptions): Promise<Record<string, Column>>;
  readSync(options?: ReadOptions): Record<string, Column>;
  /** Single rows, in the order given. */
  take(rows: Rows, columns?: ColumnRef[]): Promise<Record<string, Column>>;
  takeSync(rows: Rows, columns?: ColumnRef[]): Record<string, Column>;
  /** The rows whose value is from low to high; high left out: equal to low. */
  find(column: ColumnRef, low: TestValue, high?: TestValue): Promise<RowNumbers>;
  findSync(column: ColumnRef, low: TestValue, high?: TestValue): RowNumbers;
  /** The rows of every key, in one pass over the column. */
  findMany(column: ColumnRef, keys: ColumnInput): Promise<RowNumbers[]>;
  findManySync(column: ColumnRef, keys: ColumnInput): RowNumbers[];
  filter(where: Test[], options?: { any?: boolean }): Promise<RowNumbers>;
  filterSync(where: Test[], options?: { any?: boolean }): RowNumbers;
  /** The same as find for a path in a column of documents, such as "orders[].sku". */
  findInDocuments(column: ColumnRef, path: string, low: TestValue, high?: TestValue): Promise<RowNumbers>;
  findInDocumentsSync(column: ColumnRef, path: string, low: TestValue, high?: TestValue): RowNumbers;
  /** Ids of rows: given once and kept while the row lives. */
  rowIds(start?: number, count?: number): Promise<RowNumbers>;
  rowIdsSync(start?: number, count?: number): RowNumbers;
  /** One field of one document; undefined: it is not there. */
  field(column: ColumnRef, row: number, path: string): Promise<JsonValue | undefined>;
  fieldSync(column: ColumnRef, row: number, path: string): JsonValue | undefined;
  /** The paths of a column of documents with the types of their values. */
  fields(column: ColumnRef): Promise<Record<string, string[]>>;
  fieldsSync(column: ColumnRef): Record<string, string[]>;
  stats(): Promise<TableStats>;
  statsSync(): TableStats;
  /** Checks every hash and reads every column whole; an error says what is wrong. */
  verify(): Promise<void>;
  verifySync(): void;
  toCsv(path: string, options?: DumpOptions): Promise<void>;
  toCsvSync(path: string, options?: DumpOptions): void;
  toJsonLines(path: string, options?: DumpOptions): Promise<void>;
  toJsonLinesSync(path: string, options?: DumpOptions): void;
  scan(options?: ScanOptions): Promise<Scan>;
  scanSync(options?: ScanOptions): Scan;
  /** The batches of a scan, which is closed at the end. */
  batches(options?: ScanOptions): AsyncGenerator<Batch, void, void>;
  batchesSync(options?: ScanOptions): Generator<Batch, void, void>;
  /** One value in pieces; null: it is a null. */
  openValue(column: ColumnRef, row: number): Promise<Value | null>;
  openValueSync(column: ColumnRef, row: number): Value | null;
  /** Closes the file as soon as no scan and no value reads from it. */
  close(): void;
  [Symbol.dispose](): void;
}
export type SafeTable = Table & { /** The fingerprint of the key that signed. */ readonly signedBy: string | null; /** The key that has sealed it, or "password". */ readonly sealedBy: string | null; readonly signed: Record<string, string> };

export class Scan implements Iterable<Batch>, AsyncIterable<Batch> {
  private constructor();
  /** null after the last batch. */
  next(): Promise<Batch | null>;
  nextSync(): Batch | null;
  /** The next batch begins at this row, or at the next one that passes the tests. */
  seek(row: number): Promise<void>;
  seekSync(row: number): void;
  close(): void;
  [Symbol.dispose](): void;
  [Symbol.iterator](): Generator<Batch, void, void>;
  [Symbol.asyncIterator](): AsyncGenerator<Batch, void, void>;
}
export class Value implements AsyncIterable<Uint8Array> {
  private constructor();
  readonly size: number;
  /** The next bytes, at most `most` (256 KiB); none at the end. */
  read(most?: number): Promise<Uint8Array>;
  readSync(most?: number): Uint8Array;
  seek(at: number): Promise<void>;
  seekSync(at: number): void;
  close(): void;
  [Symbol.dispose](): void;
  [Symbol.asyncIterator](): AsyncGenerator<Uint8Array, void, void>;
}

/* ---- writing */

/** How a change is made. */
export interface ChangeOptions {
  /** Keeps a version of the table as it was before. */ versioned?: boolean;
  /** A scope saved in the file: which of the touched cells the version keeps. */ scope?: string;
  /** A text stored with the version. */ label?: string;
  /** For so many days what the change deletes or replaces can be got back: a version that ends by itself. */ keepDays?: number;
  /** Old values that no version keeps can never be read. Their bytes: false: gone when the call returns; true or not given: gone when the file was left alone for a while or the program ends. */ purgeLater?: boolean;
  /** Changes that may wait before one folds them in. */ maxChanges?: number;
}
export interface WriteOptions extends ChangeOptions {
  /** Of zstd; below 0: nothing is compressed. */ level?: number;
  /** 0, 1: smaller, 2: as small as possible. */ optimize?: 0 | 1 | 2;
  /** MB/s that reading should reach. */ readSpeed?: number;
  /** Seconds for the search of the smallest file. */ budget?: number;
  chunkBytes?: number; partitionRows?: number; threads?: number; vocabulary?: number; filters?: boolean;
  /** Sorts the rows by this column. */ clusterBy?: string;
  /** With it: the order in which the rows were given is not stored, so the file is smaller and that order is gone. */ forgetOrder?: boolean;
  /** Intel QAT finds the repetitions for zstd (levels 1 to 12); the write fails where there is no such device. */ qat?: boolean;
  /** JPEG files in columns of images are stored a fifth smaller and come back byte for byte, but reading takes longer. */ lepton?: boolean;
  /** Columns that get a directory for fast finding of equal values. */ hashDirectory?: string[];
  /** 0 to 50 percent of redundancy for repairs. */ fecPercent?: number;
  /** New rows may bring names behind those an enum has. */ newNames?: boolean;
  /** Of a new file: a name such as 'readonly' or 'append-only', or letters of rwacduvp. */ permissions?: string; /** false: it never keeps versions of its own. */ versionsInside?: boolean;
  /** A file for openSafe. */ safe?: boolean; /** With it, so that parts can be checked alone. */ hashes?: boolean;
}
export interface WriterOptions extends WriteOptions {
  mode?: WriteMode; /** Upsert: the key column. */ key?: string;
  /** 0: 2^20 rows. */ batchRows?: number; /** 0: 64 MiB. */ batchBytes?: number;
}
export class Writer {
  private constructor();
  static open(path: string, options?: WriterOptions): Promise<Writer>;
  static openSync(path: string, options?: WriterOptions): Writer;
  write(columns: Columns): Promise<void>;
  writeSync(columns: Columns): void;
  /** WriteMode.Update: new values for rows by number. */
  update(rows: Rows, columns: Columns): Promise<void>;
  updateSync(rows: Rows, columns: Columns): void;
  /** WriteMode.Delete: the rows go at finish, together. */
  delete(rows: Rows): Promise<void>;
  deleteSync(rows: Rows): void;
  /** One row whose value in `column` comes in pieces, such as from a stream. row: its number, for WriteMode.Update. After an error only abort is left. */
  writeFrom(columns: Columns, column: string, source: AsyncIterable<Uint8Array | string> | Iterable<Uint8Array | string>, row?: number): Promise<void>;
  /** All that is left of a scan. */
  writeScan(scan: Scan): Promise<void>;
  writeScanSync(scan: Scan): void;
  flush(): Promise<void>;
  flushSync(): void;
  /** Writes the rest; a new table appears now. version: the last one made, 0: none. */
  finish(): Promise<{ rows: number; version: number }>;
  finishSync(): { rows: number; version: number };
  /** Drops the rows that are not written yet. Does nothing after finish. */
  abort(): void;
  [Symbol.dispose](): void;
}

export function write(path: string, columns: Columns, options?: WriteOptions): Promise<void>;
export function writeSync(path: string, columns: Columns, options?: WriteOptions): void;
/* Changes give the number of the version they made, 0: none. */
export function append(path: string, columns: Columns, options?: WriteOptions): Promise<number>;
export function appendSync(path: string, columns: Columns, options?: WriteOptions): number;
export function appendColumns(path: string, columns: Columns, options?: WriteOptions): Promise<number>;
export function appendColumnsSync(path: string, columns: Columns, options?: WriteOptions): number;
export type Change = { append: Columns } | { upsert: Columns; key: string } | { update: Columns; rows: Rows } | { delete: Rows };
/** Many changes as one: all of them or none, and at most one version. Row numbers are those of the table before the call. */
export function apply(path: string, changes: Change[], options?: WriteOptions): Promise<number>;
export function applySync(path: string, changes: Change[], options?: WriteOptions): number;
export function upsert(path: string, key: string, columns: Columns, options?: WriteOptions): Promise<number>;
export function upsertSync(path: string, key: string, columns: Columns, options?: WriteOptions): number;
export function updateRows(path: string, rows: Rows, columns: Columns, options?: WriteOptions): Promise<number>;
export function updateRowsSync(path: string, rows: Rows, columns: Columns, options?: WriteOptions): number;
export function deleteRows(path: string, rows: Rows, options?: WriteOptions): Promise<number>;
export function deleteRowsSync(path: string, rows: Rows, options?: WriteOptions): number;
export function dropColumns(path: string, names: string[], options?: WriteOptions): Promise<number>;
export function dropColumnsSync(path: string, names: string[], options?: WriteOptions): number;
/** Folds waiting changes in and writes the file again. */
export function compact(path: string, options?: WriteOptions): Promise<void>;
export function compactSync(path: string, options?: WriteOptions): void;
/** The table as it was right before change `version`; rows: touched by it. */
export interface VersionInfo { version: number; rows: number; bytes: number; time: Date; pending: boolean; what: string; label: string; scope: string; /** when it ends (keepDays); null: never */ until: Date | null }
export function versions(path: string): Promise<VersionInfo[]>;
export function versionsSync(path: string): VersionInfo[];
/** Removes the versions below `before`, from the bytes too. */
export function dropVersions(path: string, before: number): Promise<void>;
export function dropVersionsSync(path: string, before: number): void;
/** Writes all history as small as possible. deep: how many differences reading an old value may undo, 0: 16. */
export function packVersions(path: string, deep?: number): Promise<void>;
export function packVersionsSync(path: string, deep?: number): void;
export function changesPending(path: string): Promise<{ changes: number; bytes: number }>;
export function changesPendingSync(path: string): { changes: number; bytes: number };
/** What differs between two versions, 0: now. */
export function diff(path: string, from: number, to?: number, scope?: string): Promise<JsonValue>;
export function diffSync(path: string, from: number, to?: number, scope?: string): JsonValue;
/** Makes the table, or the cells of a saved scope, what it was right before change `version`. */
export function restore(path: string, version: number, options?: WriteOptions): Promise<number>;
export function restoreSync(path: string, version: number, options?: WriteOptions): number;
export function scopes(path: string): Promise<Record<string, JsonValue>>;
export function scopesSync(path: string): Record<string, JsonValue>;
/** A CSV file (with a head line) or JSON lines into a new table -> its rows. */
export function fromCsv(source: string, path: string, options?: WriteOptions): Promise<number>;
export function fromCsvSync(source: string, path: string, options?: WriteOptions): number;
export function fromJsonLines(source: string, path: string, options?: WriteOptions): Promise<number>;
export function fromJsonLinesSync(source: string, path: string, options?: WriteOptions): number;

/* ---- repair, signatures, encryption */

export function fecAdd(path: string, percent: number): Promise<void>;
export function fecAddSync(path: string, percent: number): void;
/** How many pieces are damaged. */
export function fecVerify(path: string): Promise<number>;
export function fecVerifySync(path: string): number;
/** How many pieces were repaired; fix false: could be. */
export function fecRepair(path: string, fix?: boolean): Promise<number>;
export function fecRepairSync(path: string, fix?: boolean): number;
/** Two files with a new key -> its fingerprint. */
export function keygen(privateKey: string, publicKey: string, password?: string): Promise<string>;
export function keygenSync(privateKey: string, publicKey: string, password?: string): string;
/** A signature in a file of its own, path + ".sig" -> its path. */
export function sign(path: string, privateKey: string, options?: { signature?: string; password?: string }): Promise<string>;
export function signSync(path: string, privateKey: string, options?: { signature?: string; password?: string }): string;
/** The fingerprint of the key; an error: the signature is not right. */
export function checkSignature(path: string, publicKey: string, signature?: string): Promise<string>;
export function checkSignatureSync(path: string, publicKey: string, signature?: string): string;
export interface SignInsideOptions { password?: string; file?: string; /** "now" or YYYY-MM-DDTHH:MM:SSZ. */ time?: string; version?: number }
/** Signs a safe file with a block behind it, and what the options name with it -> the fingerprint of the key. */
export function signInside(path: string, privateKey: string, options?: SignInsideOptions): Promise<string>;
export function signInsideSync(path: string, privateKey: string, options?: SignInsideOptions): string;
export function signRemove(path: string): Promise<void>;
export function signRemoveSync(path: string): void;
/** Encrypts a file with 32 secret bytes. That hides it; who made it is what a signature says. */
export function seal(path: string, out: string, secret: Uint8Array): Promise<void>;
export function sealSync(path: string, out: string, secret: Uint8Array): void;
export function unseal(path: string, out: string, secret: Uint8Array): Promise<void>;
export function unsealSync(path: string, out: string, secret: Uint8Array): void;

/* ---- database files */

/** Decimals and dates of SQL are texts, exactly as they are kept. */
export class Decimal { constructor(text: string | number | bigint); readonly text: string; toString(): string; toJSON(): string }
export class SqlDate { constructor(text: string); readonly text: string; toString(): string; toJSON(): string }
/** A document as a parameter. */
export class Json { constructor(value: unknown); readonly value: unknown }
export type SqlParameter = null | undefined | boolean | number | bigint | string | Uint8Array | Date | Decimal | SqlDate | Json;
/** bigint: a whole number that a number cannot hold. */
export type SqlValue = null | boolean | number | bigint | string | Uint8Array | Decimal | SqlDate | JsonValue;
export interface SqlResult<R extends SqlValue[] = SqlValue[]> {
  columns: string[]; rows: R[]; rowCount: number;
  /** Rows added, changed or removed. */ changed: number;
  /** The last number that a counting column was given, 0: none. */ lastId: number | bigint;
  /** What the command did not do as its words say. */ notice: string;
}
export interface DatabaseOptions {
  create?: boolean; readOnly?: boolean; noCompanion?: boolean;
  /** With a write-ahead log: a power cut may take the last commits. */ normal?: boolean;
  /** Old values of UPDATE and DELETE leave the file with every change, not once when it is idle or closed; slow on large tables. */ purgeNow?: boolean;
  /** For so many days what a change deletes or replaces can be got back, as with ChangeOptions.keepDays. */ keepDays?: number;
  /** Milliseconds for the lock of writers, 0: ten seconds. */ wait?: number;
  /** For one command, 0: 256 MiB. */ memory?: number;
  database?: string;
}
export interface SqlOptions { /** Ends the command. */ signal?: AbortSignal }
export class Database {
  private constructor();
  static open(path: string, options?: DatabaseOptions): Promise<Database>;
  static openSync(path: string, options?: DatabaseOptions): Database;
  /** One command. Values belong into params ($1, ? or :name), never into the text. */
  exec<R extends SqlValue[] = SqlValue[]>(sql: string, params?: SqlParameter[], options?: SqlOptions): Promise<SqlResult<R>>;
  execSync<R extends SqlValue[] = SqlValue[]>(sql: string, params?: SqlParameter[]): SqlResult<R>;
  /** The rows of a large answer one by one. */
  query<R extends SqlValue[] = SqlValue[]>(sql: string, params?: SqlParameter[], options?: SqlOptions): AsyncGenerator<R, void, void>;
  /** One document command, such as {find: "orders", filter: {}}. */
  doc(command: object | string, options?: { signal?: AbortSignal }): Promise<JsonValue>;
  docSync(command: object | string): JsonValue;
  /** Runs f in a transaction: commits when it is done, rolls back when it fails. now: takes the lock of writers at once, so the commit cannot conflict. */
  transaction<T>(f: (db: Database) => T | Promise<T>, options?: { now?: boolean }): Promise<T>;
  begin(now?: boolean): Promise<void>;
  beginSync(now?: boolean): void;
  commit(): Promise<void>;
  commitSync(): void;
  /** to: a savepoint. */
  rollback(to?: string): Promise<void>;
  rollbackSync(to?: string): void;
  savepoint(name: string): Promise<void>;
  savepointSync(name: string): void;
  release(name: string): Promise<void>;
  releaseSync(name: string): void;
  /** Where the names of tables are looked up. */
  use(database: string): Promise<void>;
  useSync(database: string): void;
  databases(): Promise<JsonValue[]>;
  databasesSync(): JsonValue[];
  createDatabase(name: string, settings?: object): Promise<void>;
  createDatabaseSync(name: string, settings?: object): void;
  renameDatabase(name: string, to: string): Promise<void>;
  renameDatabaseSync(name: string, to: string): void;
  dropDatabase(name: string): Promise<void>;
  dropDatabaseSync(name: string): void;
  tables(): Promise<JsonValue[]>;
  tablesSync(): JsonValue[];
  rules(table: string): Promise<JsonValue>;
  rulesSync(table: string): JsonValue;
  rename(table: string, to: string): Promise<void>;
  renameSync(table: string, to: string): void;
  drop(table: string): Promise<void>;
  dropSync(table: string): void;
  /** Writes one table in one piece. */
  fold(table: string): Promise<void>;
  foldSync(table: string): void;
  /** A table as a file of its own. */
  toPlain(table: string, path: string): Promise<void>;
  toPlainSync(table: string, path: string): void;
  /** Tests every rule on every row; bad: how many rows break one. */
  verify(table?: string): Promise<{ bad: number; report: JsonValue[] }>;
  verifySync(table?: string): { bad: number; report: JsonValue[] };
  /** Small commits go to a log first. */
  wal(on: boolean): Promise<void>;
  walSync(on: boolean): void;
  checkpoint(): Promise<void>;
  checkpointSync(): void;
  /** The file without dead bytes. into: as another file. */
  vacuum(into?: string): Promise<void>;
  vacuumSync(into?: string): void;
  state(): Promise<JsonValue>;
  stateSync(): JsonValue;
  /** Triggers, functions, procedures and scripts. texts: with what they say. */
  programs(texts?: boolean): Promise<JsonValue>;
  programsSync(texts?: boolean): JsonValue;
  /** They may run on this computer. hash: the one of the list that was shown. */
  approvePrograms(hash: string): Promise<void>;
  approveProgramsSync(hash: string): void;
  /** A CREATE [OR REPLACE] command. revision: of the list it was made from. */
  saveProgram(text: string, revision?: number): Promise<void>;
  saveProgramSync(text: string, revision?: number): void;
  dropProgram(kind: string, name: string): Promise<void>;
  dropProgramSync(kind: string, name: string): void;
  /** Looks for mistakes; nothing is saved, nothing runs. */
  checkProgram(text: string): Promise<JsonValue>;
  checkProgramSync(text: string): JsonValue;
  /** The text of a program, or of many commands, for an editor: words, all mistakes, the parts of the head, places of the commands, and what they name that is not there. */
  lookAtProgram(text: string): Promise<JsonValue>;
  lookAtProgramSync(text: string): JsonValue;
  /** The text with other settings: name, time, events, columns, table, each, condition, parameters, returns or body. Nothing is saved. */
  setProgram(text: string, settings: object): Promise<string>;
  setProgramSync(text: string, settings: object): string;
  /** What is different from the state that was approved last on this computer. */
  programChanges(): Promise<JsonValue>;
  programChangesSync(): JsonValue;
  /** Where programs name a table, function, procedure or script. */
  programUses(kind: string, name: string): Promise<JsonValue>;
  programUsesSync(kind: string, name: string): JsonValue;
  /** Another name, on or off, as one change. */
  alterProgram(spec: { kind: string; name: string; to?: string; off?: boolean }, revision?: number): Promise<void>;
  alterProgramSync(spec: { kind: string; name: string; to?: string; off?: boolean }, revision?: number): void;
  /** CREATE commands of programs, one after the other: all of them, or none. */
  importPrograms(text: string, revision?: number): Promise<void>;
  importProgramsSync(text: string, revision?: number): void;
  /** GRANT and REVOKE commands, one after the other as one change: all of them, or none. */
  changeRights(text: string, revision?: number): Promise<void>;
  changeRightsSync(text: string, revision?: number): void;
  /** A test run: until endTrial nothing is saved. */
  beginTrial(): Promise<void>;
  beginTrialSync(): void;
  /** Takes everything back, and gives the COMMITs and the triggers AFTER COMMIT that were not done. */
  endTrial(): Promise<JsonValue>;
  endTrialSync(): JsonValue;
  /** Starts and guides a run that stops at breakpoints and goes on step by step; ask and answer: vdb_code_step in db.h. */
  step(ask: object): Promise<JsonValue>;
  stepSync(ask: object): JsonValue;
  /** Commands that are written and run in the .qvcol itself: save, add, get, list, drop, clear, run, again; ask and answer: vdb_code_text in db.h. */
  texts(ask: object): Promise<JsonValue>;
  /** Saves, reads, lists, renames and drops saved views of blocks; ask and answer: vdb_code_sheet in db.h. */
  sheet(ask: object): Promise<JsonValue>;
  sheetSync(ask: object): JsonValue;
  textsSync(ask: object): JsonValue;
  /** For files with SET RIGHTS passwords. */
  login(name: string, password: string): Promise<void>;
  loginSync(name: string, password: string): void;
  logout(): Promise<void>;
  logoutSync(): void;
  /** Takes the file for key commands until that is closed. memory: for decoded values, 0: 256 MiB. */
  keys(options?: { sync?: KeySync; memory?: number }): Promise<Keys>;
  /** Ends the command that runs now, with an error. */
  stop(): void;
  /** Rolls an open transaction back. */
  close(): Promise<void>;
  closeSync(): void;
  [Symbol.asyncDispose](): Promise<void>;
}
export interface ConvertOptions { kind?: 'auto' | 'postgres' | 'mysql' | 'sqlite' | 'mongo' | 'redis'; /** The first value that cannot be kept as it is ends it. */ strict?: boolean; database?: string; target?: string; tables?: string[] }
/** A dump into a database file, all of it or nothing -> a report. */
export function importDump(dump: string, path: string, options?: ConvertOptions): Promise<JsonValue>;
export function importDumpSync(dump: string, path: string, options?: ConvertOptions): JsonValue;
export function exportDump(path: string, dump: string, options: ConvertOptions): Promise<JsonValue>;
export function exportDumpSync(path: string, dump: string, options: ConvertOptions): JsonValue;
/** One state of the whole file, while others go on. */
export function backup(path: string, target: string): Promise<void>;
export function backupSync(path: string, target: string): void;
export function isDatabase(path: string): Promise<boolean>;
export function isDatabaseSync(path: string): boolean;
/** The path under which Table.open and all functions on files find a table of a database file. */
export function tableAddress(path: string, database: string, table: string): string;

/* ---- Keys */

export type KeyWord = string | number | bigint | Uint8Array;
export type KeyValue<B = string> = null | string | number | bigint | boolean | B | KeyError | KeyValue<B>[] | Map<unknown, KeyValue<B>>;
export class Keys {
  private constructor();
  connect(): KeySession;
  flush(): Promise<void>;
  /** Ends commands that wait, writes, closes all sessions and gives the Database back. If it cannot write, everything stays open. */
  close(): Promise<void>;
  [Symbol.asyncDispose](): Promise<void>;
}
/** SELECT, MULTI, WATCH and SUBSCRIBE belong to one session. A command that waits needs a thread of the pool of Node (UV_THREADPOOL_SIZE) meanwhile. */
export class KeySession {
  private constructor();
  /** An error answer is thrown as a KeyError; inside of a list it stays a value. */
  run(...words: KeyWord[]): Promise<KeyValue>;
  /** Values as bytes. */
  runBytes(...words: KeyWord[]): Promise<KeyValue<Uint8Array>>;
  /** The messages of channels that came in since. */
  messages(): Promise<KeyValue[]>;
  close(): void;
  [Symbol.dispose](): void;
}

/* ---- log and audit trail. VCOL_LOG, VCOL_LOG_DIR and VCOL_AUDIT work without these calls */

export interface LogLimits { /** 0: as it is, -1: no limit. */ maxAgeDays?: number; maxFiles?: number; maxTotalBytes?: number; maxFileBytes?: number; compressAfterDays?: number }
export interface LogRecord { time: string; seq: number; level: 'trace' | 'debug' | 'info' | 'warn' | 'error' | 'fatal'; sub: string; msg: string; code?: string; errno?: number; file?: string; line?: number; trace?: string; span?: string; fields?: Record<string, JsonValue> }
export const log: {
  /** level: "info", or "info,wal=trace". */
  start(options?: { level?: string; dir?: string; app?: string; sync?: boolean; queueSlots?: number; dropOldest?: boolean; hideNames?: boolean; withErrorText?: boolean; noEnv?: boolean; noOutput?: boolean; limits?: LogLimits }): Promise<void>;
  stop(): Promise<void>;
  flush(timeoutMs?: number): Promise<void>;
  levels(levels?: string): Promise<Record<string, string>>;
  limits(limits: LogLimits): Promise<void>;
  addOutput(output: { to: 'console' | 'dir' | 'syslog' | 'socket' | 'database'; level?: string; format?: 'text' | 'json' | 'logfmt'; stdout?: boolean; dir?: string; host?: string; port?: number; tcp?: boolean; path?: string; documents?: boolean }): Promise<void>;
  removeOutput(name: string): Promise<void>;
  metrics(): Promise<JsonValue>;
  metricsText(): Promise<string>;
  /** Gives every record of the library to f, and starts the log if needed. Not with sync. */
  to(f: (record: LogRecord) => void, levels?: string): void;
};
export interface AuditReport { good: boolean; events: number; marks: number; unknown_marks: number; marked: number; torn_bytes: number; bad_line: number; file: string; why: string }
/** Options of a task: those of workers/workport.h, also written as keepDays for keep_days. Whole numbers above 2 ** 53 in a result lose their last places. */
export interface WorkOptions {
  path?: string; database?: string; table?: string; sql?: string; params?: unknown[]; command?: object;
  columns?: string[]; start?: number; count?: number; version?: number; deep?: boolean; rows?: object[] | number[]; from?: string; to?: string; key?: string; password?: string;
  percent?: number; fix?: boolean; replace?: boolean; kind?: string; target?: string; tables?: string[]; strict?: boolean;
  level?: number; versioned?: boolean; label?: string; keepDays?: number; scope?: string;
  /** Of the task "archive": pack, unpack, list, .. Its other options stand in porting/tools/archive/archive.h. */
  do?: string; [option: string]: unknown;
  /** Which of the waiting ones is next: the one that came first, or the one that came last. */
  order?: 'queue' | 'stack';
  /** -8 to 7. */
  priority?: number;
  /** Before all others. */
  first?: boolean;
}
export interface WorkTask<T = any> extends Promise<T> {
  readonly task: number;
  /** true: it had not begun, and will not: the promise is rejected with the kind "cancelled". */
  cancel(): boolean;
}
/** Formulas, filters, sorting, groups, pivots, lookups and the data of charts, as a spreadsheet has them, over a table of any size: utils/blocks/blocks.h. { do: 'catalog' } names all of it and needs no path.
 * Parameters, goal seek ({ do: 'seek' }), tables of what-if ({ do: 'whatif' }) and conditional formats (formats of run, or into an Excel file with { do: 'excel', to }) are part of it; { sheet: 'north' } is a view saved with Database.sheet(). */
export function blocks(command: object, path?: string): Promise<any>;
/** What people say about the data of a file: descriptions of its tables, summaries, inputs, sheets and pages, beside it in NAME.dvcol. what: 'list' (check), 'get' (number), 'uses' (number),
 * 'save' (revision, objects), 'drop' (revision, numbers, anyway) or 'rename' (revision; number or table and column; to). See utils/dataset/dataset.h */
export function dataset(what: 'list' | 'get' | 'uses' | 'save' | 'drop' | 'rename', path: string, options?: object): Promise<any>;
/** What lies in the Config.vcol of a folder, the file that holds what belongs to its data. path: the folder or a file in it. See utils/config/config.h */
export function config(what: 'list' | 'check' | 'out' | 'take' | 'drop' | 'tidy', path: string, options?: object): Promise<any>;
/** Which file it is, whatever it is called; 'new': a copy made by hand becomes a file of its own. See utils/identity/identity.h */
export function identity(what: 'show' | 'new', path: string): Promise<any>;
/** What was done with a file and how that went. See utils/filelog/filelog.h */
export function filelog(what: 'on' | 'off' | 'state' | 'list' | 'flush' | 'discard', path: string, options?: object): Promise<any>;
/** What people say about an archive, versions or a file system. See utils/notes/notes.h */
export function descriptions(what: 'list' | 'get' | 'save' | 'drop', path: string, options?: object): Promise<any>;
/** NAME.pkg.vcol, data and all that belongs to them as one file, to send or keep. See utils/package/package.h */
export function pack(what: 'pack' | 'list' | 'check' | 'unpack' | 'join', options: object): Promise<any>;
/** A Vcol file that lies in another one: its use and tables, whether all of it is right, a name to read it by in this process. See utils/nested/nested.h */
export function nested(what: 'info' | 'verify' | 'open' | 'close', options: { path?: string; place?: string; name?: string; untrusted?: boolean }): Promise<any>;
/** When waiting changes are saved: for a file (kept beside it, so they go with it), or as the default of this account without path. Times in ms, 0: this one is off. See utils/autosave/autosave.h */
export function autosave(what: 'show' | 'on' | 'off' | 'set' | 'reset', options?: { path?: string; after_ms?: number; every_ms?: number }): Promise<{ on: boolean; after_ms: number; every_ms: number; own: boolean; kept: 'file' | 'account' | 'default'; path: string | null }>;
export type ViewKind = 'markdown' | 'hex' | 'text' | 'docx' | 'pdf' | 'data' | 'media';
/** Files that are no tables, to look at and to change. 'open' gives view, a number for 'ask' and 'close'. place: a file that lies in the .vcol at path, '2026/notes.md' or 'files.data[7]'.
 * What each viewer can be asked: the headers in utils/viewers; the rest: utils/viewing/viewing.h */
export function view(what: 'kind', options: { path: string }): Promise<{ kind: string; as: string | null; sure: boolean }>;
export function view(what: 'open', options: { path: string; place?: string; kind?: ViewKind; as?: string; password?: string; change?: boolean; new?: boolean }): Promise<{ view: number; kind: ViewKind; state: any }>;
export function view(what: 'ask', options: { view?: number; kind?: ViewKind; ask: { do: string; [key: string]: unknown } }): Promise<any>;
export function view(what: 'close', options: { view: number; drop?: boolean }): Promise<any>;
export function view(what: 'list'): Promise<{ view: number; kind: ViewKind; path: string; place: string | null; change: boolean; unsaved: boolean }[]>;
/** Files in a .vcol, opened in other programs of this computer and brought back. See utils/viewers/linker.h */
export function link(what: 'apps' | 'open' | 'list' | 'state' | 'take' | 'close', options?: { name?: string; app?: string; edit?: boolean; path?: string; file?: string; column?: string; row?: number;
  archive?: string; disk?: string; entry?: string; id?: string; anyway?: boolean; drop?: boolean }): Promise<any>;
/** Documents, tables and slides through a LibreOffice that the user has installed and switched on. See utils/viewers/external/libreoffice/libreoffice.h */
export function office(what: 'state' | 'on' | 'off' | 'kinds' | 'convert' | 'view' | 'close', options?: { path?: string; out?: string; to?: string; replace?: boolean; sheet?: string | number; limit_s?: number; id?: string }): Promise<any>;
/** Films and sounds through an ffmpeg of the user. See utils/viewers/external/ffmpeg/ffmpeg.h */
export function ffmpeg(what: string, options?: { path?: string; [key: string]: unknown }): Promise<any>;
/** Patterns in texts, files, archives, file systems, tables and their versions. See utils/viewers/regex/regex.h */
export function search(what: 'check' | 'find' | 'count' | 'replace', options: { pattern: string | string[]; path?: string; archive?: string; disk?: string; table?: string; on?: string; [key: string]: unknown }): Promise<any>;
/** Seals of files: who wrote it, unchanged since, and hidden or encrypted if wanted. what: 'keygen' (key, pub), 'seal' (path, key; to, level, out), 'info', 'check', 'unseal' (path, key), 'open' (path, key): a name that everything that reads takes, 'close' (seal) or 'forget'. See porting/tools/connect/connect.h */
export function seals(what: string, options?: Record<string, unknown>): Promise<any>;
/** The encrypted file of users: 'place', 'init', 'list', 'add', 'set', 'remove', 'check' (user, password), 'rekey', 'providers', 'provider', 'remove_provider', 'protect', 'unprotect' (path) and 'unlock' (path); all but place with key. See porting/tools/connect/connect.h */
export function users(what: string, options?: Record<string, unknown>): Promise<any>;
/** Live copies of a database file: 'init' (path, node), 'status', 'wait', 'promote', 'leave', 'serve' (path, socket) and 'follow' (path, node, socket) until 'stop' (replica), 'list'. See porting/tools/connect/connect.h */
export function replica(what: string, options?: Record<string, unknown>): Promise<any>;
/** A folder of files as one table with its states: 'list', 'read', 'add', 'remove', 'compact', 'vacuum'; 'files' below folders such as day=2026-12-30, and 'name' for such a folder. See porting/tools/connect/connect.h */
export function folder(what: string, options?: Record<string, unknown>): Promise<any>;
/** The file system in a .vcol file as a folder of this computer: 'open' (path, at), 'close' (mount or at), 'list'. See porting/tools/connect/connect.h */
export function mount(what: string, options?: Record<string, unknown>): Promise<any>;
/** A lock that runs out by itself: 'take' (path, ms), 'renew', 'check', 'drop' (lease). See porting/tools/connect/connect.h */
export function lease(what: string, options?: Record<string, unknown>): Promise<any>;
/** Values from task to task, first in, first out: 'new' (size), 'send' (channel, value, ms), 'receive' (channel, ms), 'close', 'free'. See porting/tools/connect/connect.h */
export function channel(what: string, options?: Record<string, unknown>): Promise<any>;
/** Files by their age: path, rules [{files, days, then: 'remove', 'move' (to), 'compact' or 'tell'}]; only with apply something is changed. Files of a dataset or of a set are never touched. See porting/tools/connect/connect.h */
export function tidy(path: string, rules: { files?: string; days: number; then?: 'remove' | 'move' | 'compact' | 'tell'; to?: string }[], options?: { apply?: boolean; now_ms?: number }): Promise<{ files: { path: string; then: string; done: boolean; error: string | null }[] }>;
/** Parts of one tree or graph of a table, without reading its whole column: 'tree', 'children', 'subtree', 'values', 'graph', 'near', 'touching'; path, column, row, node. See porting/tools/connect/connect.h */
export function nodes(what: string, options?: Record<string, unknown>): Promise<any>;
/** A file on another computer, read there in place: 'open' (address, key, server, path) gives a name that everything that reads takes, until 'close' (far). See porting/tools/connect/connect.h */
export function far(what: 'open' | 'close', options: { address?: string; key?: string; password?: string; server?: string; path?: string; far?: number }): Promise<any>;
/** A state machine in a cell, what its definition says; nothing is run: 'next' (path, column, row, state; event, value or waited_ms) or 'doubts'. See porting/tools/connect/parts.h */
export function machine(what: string, options?: Record<string, unknown>): Promise<any>;
/** Trees and graphs of other programs: 'in' (from, path), 'out' (path, to), 'of' (edges, nodes, path): a graph from tables, 'tree' (parents, path). Nothing in such a file is run. See porting/tools/connect/parts.h */
export function graphs(what: string, options?: Record<string, unknown>): Promise<any>;
/** About a table or a file: 'schema', 'personal', 'compare' (with), 'check' (schema), 'advice', 'note', 'set_note', 'undo', 'split' (to, rows), 'domain', 'phone', 'yaml', 'keygen' (key, pub), 'crash' (to), 'crash_off'. See porting/tools/connect/parts.h */
export function about(what: string, options?: Record<string, unknown>): Promise<any>;
/** The add-ons that the user has: 'list', 'table', 'test', 'off', 'remove' (name) or 'run' (name, operation, path). Only the program vcol takes one in or switches it on. See porting/tools/connect/parts.h */
/** see porting/tools/connect/parts.h */
export function files(what: 'check' | 'verify' | 'digest' | 'count', options: { paths?: string[]; path?: string; pattern?: string }): Promise<{ good: number; bad: number; files: { path: string; error: string | null; sha256?: string; bytes?: number; rows?: number }[] }>;
export function addon(what: string, options?: Record<string, unknown>): Promise<any>;
/** Workbooks of Excel. what: 'sheets' (from), 'import' (from, path; sheet, table, database, every, noNames) or 'export' (path, to; tables, columns, count, database, cut, replace) */
export function excel(what: 'sheets' | 'import' | 'export', options: object): Promise<any>;
export type PartitionSplit = { by?: 'rows'; rows?: number; files?: number } | { by: 'sizes'; sizes: number[] } | { by: 'shuffle'; files: number; seed?: number }
  | { by: 'value'; column: string; unit?: 'year' | 'month' | 'day'; most?: number } | { by: 'hash'; column: string; files: number };
export interface PartitionOptions {
  table?: string; rows?: object[]; from?: string; fromTable?: string; fromDatabase?: string; sheet?: string;
  split?: PartitionSplit; columnSets?: string[][]; database?: boolean; safe?: boolean; level?: number;
  columns?: string[]; ids?: number[]; start?: number; count?: number; to?: string; replace?: boolean;
  limitRows?: number; limitBytes?: number; ecc?: 0 | 20 | 50 | 80; file?: number; folders?: number;
  files?: (string | { path: string; name?: string; table?: string; database?: string })[];
}
export interface TablesOptions {
  table?: string; to?: string; rows?: object[]; from?: string; fromTable?: string; fromDatabase?: string; sheet?: string;
  files?: (string | { path: string; name?: string; table?: string; database?: string })[]; tables?: string[]; append?: boolean; replace?: boolean; level?: number;
}
/** The tables of one plain file. tableAddress(path, 'main', table) is the path under which one of them is read and written like a file; write() makes one that is not there yet. See db/tables.h */
export function tables(what: 'list' | 'add' | 'drop' | 'rename' | 'pack' | 'unpack', path: string, options?: TablesOptions): Promise<any>;
export type HistoryOp = 'write' | 'append' | 'update' | 'delete' | 'move' | 'create' | 'drop' | 'rename' | 'columns' | 'rules' | 'rewrite' | 'version' | 'import' | 'backup' | 'unknown';
/** What was done to a file, kept beside it in NAME.vcol.hist; a file has none until it is switched on. See utils/history/history.h */
export function history(what: 'on' | 'off' | 'state' | 'list', path: string,
  options?: { most?: number; table?: string; kind?: HistoryOp; who?: string; from?: string; to?: string; skip?: number; limit?: number }): Promise<any>;
/** Tables cut into many files, by rows, by columns or both. path: the lookup file of the set, NAME.ptn.lku. Options and answers: utils/partitions/sets.h */
export function partitions(what: 'write' | 'append' | 'update' | 'delete' | 'read' | 'export' | 'where' | 'pack' | 'list' | 'create' | 'limits' | 'clean' | 'rebuild', path: string, options?: PartitionOptions): Promise<any>;
/** A task in the threads of the library: await work('sql', { path, sql: 'SELECT ..' }). Changes of one file are done in the order in which they were started. */
export const work: {
  <T = any>(op: string, options?: WorkOptions): WorkTask<T>;
  /** card_use: percent of the busiest graphics card, -1: not known. */
  state(): { threads: number; idle: number; running: number; ready: number; tasks: number; lines: number; done: number; failed: number; held_bytes: number; card_use: number;
    may: { calculate: number; wait: number; card: number; bytes: number } };
  limits(options: { calculate?: number; wait?: number; bytes?: number; endMs?: number }): void;
  drain(ms?: number): Promise<number>;
};
export const audit: {
  /** Every change, signature, encryption and export of this process goes to a file from now on, on the disk before the call returns. key: a private key for signed marks. */
  start(path: string, options?: { key?: string; password?: string; actor?: string }): Promise<void>;
  /** An error: events are missing in the trail. */
  stop(): Promise<void>;
  event(event: { action: string; resource?: string; actor?: string; outcome?: 'ok' | 'denied' | 'error'; meta?: Record<string, string | number | boolean | null> }): Promise<void>;
  /** The newest mark. Keep it on another machine. */
  sign(): Promise<JsonValue>;
  verify(path: string, keys?: string[]): Promise<AuditReport>;
};

/* ---- a whole folder as one file, read and changed while it stays packed */

export interface ArchiveReport { files: number; bytes: number; packed: number; /** Files with which something went wrong while the rest was done. */ notes: { path: string | null; path64?: string; code: number; name: string; error: string }[] }
/** A path that is no UTF-8 is null, and its bytes are in path64 (base64). content: the same number, the same bytes. */
export interface ArchiveEntry { path: string | null; path64?: string; kind: 'file' | 'folder' | 'symlink' | 'hardlink'; size: number; mode: number; mtime_ms: number; content: number; target: string | null; target64?: string; uid?: number; gid?: number }
export interface ArchiveHit { path: string | null; path64?: string; line: number; at: number; text: string | null; text64?: string }
export interface ArchiveInfo { files: number; folders: number; contents: number; groups: number; bytes: number; size: number; index: number; dead: number; above: number; encrypted: boolean; /** With untrusted: the fingerprint of the key, "password" or "". */ sealed_by?: string }
/** 0: the limits of the library, -1: none. */
export interface ArchiveLimits { threads?: number; maxTotal?: number; maxFile?: number; maxFiles?: number; maxMemory?: number }
export interface ArchivePack extends ArchiveLimits { owners?: boolean; xattr?: boolean; sha256?: boolean; /** Packed files inside, such as zip and png, are not opened. */ keepPacked?: boolean; /** JPEG files a fifth smaller, but slower to unpack. */ lepton?: boolean; cores?: number; group?: number }
export interface ArchiveOpen extends ArchiveLimits { /** For changes too. */ write?: boolean; /** From somebody else: read by a process that is locked in (boxProgram), and never changed. */ untrusted?: boolean; /** Files NAME.pub: one of them must have sealed it. With untrusted. */ sealKeys?: string[]; sealPassword?: string; needSeal?: boolean; minSeal?: number; purgeNow?: boolean; idleMs?: number; waitMs?: number; cache?: number }
/** onlyIf: the content that the file must have now, 0: it must not be there. */
export interface ArchivePut extends ArchivePack { mode?: number; mtimeMs?: number; onlyIf?: number }
export interface ArchiveItem { name: string; from?: string; text?: string; data64?: string; kind?: 'file' | 'folder' | 'symlink'; mode?: number; mtimeMs?: number; onlyIf?: number }
export interface ArchiveOut extends ArchiveLimits { /** Nothing: everything. */ names?: string[]; replace?: boolean; linksOut?: boolean; restore?: boolean; setuid?: boolean; flat?: boolean }
export interface ArchiveGrep { name?: string; nocase?: boolean; binary?: boolean; most?: number }
type ArchiveBytes = string | ArrayBuffer | ArrayBufferView;
export class Archive {
  private constructor();
  static pack(dir: string, path: string, options?: ArchivePack): Promise<ArchiveReport>;
  static packSync(dir: string, path: string, options?: ArchivePack): ArchiveReport;
  /** As small as a new one, in its place or into the file `to`. Nobody may have it open. */
  static repack(path: string, to?: string, options?: ArchivePack): Promise<void>;
  static repackSync(path: string, to?: string, options?: ArchivePack): void;
  static isArchive(path: string): Promise<boolean>;
  static isArchiveSync(path: string): boolean;
  static open(path: string, options?: ArchiveOpen): Promise<Archive>;
  static openSync(path: string, options?: ArchiveOpen): Archive;
  /** depth 0: everything below the folder, 1: only what is right in it. */
  list(name?: string, options?: { depth?: number; most?: number }): Promise<ArchiveEntry[]>;
  listSync(name?: string, options?: { depth?: number; most?: number }): ArchiveEntry[];
  stat(name: string): Promise<ArchiveEntry>;
  statSync(name: string): ArchiveEntry;
  /** Names that fit: * stays in one folder, ** does not. */
  find(pattern: string, options?: { most?: number }): Promise<ArchiveEntry[]>;
  findSync(pattern: string, options?: { most?: number }): ArchiveEntry[];
  grep(text: string, options?: ArchiveGrep): Promise<ArchiveHit[]>;
  grepSync(text: string, options?: ArchiveGrep): ArchiveHit[];
  /** Only what it needs is unpacked. */
  read(name: string, options?: { start?: number; count?: number }): Promise<Uint8Array>;
  readSync(name: string, options?: { start?: number; count?: number }): Uint8Array;
  put(name: string, bytes: ArchiveBytes, options?: ArchivePut): Promise<ArchiveReport>;
  putSync(name: string, bytes: ArchiveBytes, options?: ArchivePut): ArchiveReport;
  /** A file, or a folder with all in it, from the disk. */
  putFrom(name: string, from: string, options?: ArchivePack): Promise<ArchiveReport>;
  putFromSync(name: string, from: string, options?: ArchivePack): ArchiveReport;
  /** All of them, or none. */
  putAll(items: ArchiveItem[], options?: ArchivePack): Promise<ArchiveReport>;
  putAllSync(items: ArchiveItem[], options?: ArchivePack): ArchiveReport;
  remove(names: string | string[]): Promise<ArchiveReport>;
  removeSync(names: string | string[]): ArchiveReport;
  move(from: string, to: string): Promise<null>;
  moveSync(from: string, to: string): null;
  unpack(dir: string, options?: ArchiveOut): Promise<ArchiveReport>;
  unpackSync(dir: string, options?: ArchiveOut): ArchiveReport;
  info(): Promise<ArchiveInfo>;
  infoSync(): ArchiveInfo;
  /** Every byte; damaged files are in the notes. */
  test(): Promise<ArchiveReport>;
  testSync(): ArchiveReport;
  /** The bytes of removed files leave the archive now. */
  clean(): Promise<{ groups_gone: number; groups_new: number; bytes_gone: number }>;
  cleanSync(): { groups_gone: number; groups_new: number; bytes_gone: number };
  /** The newest state from now on -> true: it is another one. */
  refresh(): Promise<boolean>;
  refreshSync(): boolean;
  begin(): Promise<null>;
  beginSync(): null;
  commit(): Promise<ArchiveReport>;
  commitSync(): ArchiveReport;
  rollback(): Promise<null>;
  rollbackSync(): null;
  /** All changes of f are one: all or nothing. */
  change<T>(f: (archive: this) => T | Promise<T>): Promise<T>;
  close(): Promise<void>;
  closeSync(): void;
}

/* ---- versions and branches beside a file. Options and results: porting/tools/version/version.h */

/** A number, or a name: "dev" (the newest of a branch), a label, "dev~2" (two before), "" (the newest of the open branch). */
export type VersionName = number | string;
export interface VersionJoin { note?: string; author?: string; /** What happens with a cell that both sides changed. */ prefer?: 'ask' | 'ours' | 'theirs'; dry?: boolean; force?: boolean }
/** waits: nothing has changed yet: conflicts, resolve, then finish or stop. */
export interface VersionResult { version: number | null; versions: number; conflicts: number; waits: boolean; forward: boolean; details?: JsonValue }
export interface VersionConflict { n: number; kind: string; database?: string; table: string; row: JsonValue; column: string | null; before: JsonValue; ours: JsonValue; theirs: JsonValue; take: JsonValue }
export interface VersionInit { branch?: string; author?: string; note?: string; mostDiffs?: number; mostPercent?: number; ecc?: number }
export interface VersionTable { id: number; database: string; table: string; rows: number; columns: JsonValue; rules: JsonValue }
type Fact = { [key: string]: JsonValue };
/** The versions of a table, a database file or a set of partition files, as branches. Table.open("sales.vcol@dev") reads one like a file. Every call is there as name() and nameSync(). */
export class Versions {
  constructor(path: string);
  readonly path: string;
  static init(path: string, options?: VersionInit): Promise<Versions>;
  static initSync(path: string, options?: VersionInit): Versions;
  static exist(path: string): Promise<boolean>;
  static existSync(path: string): boolean;
  /** Any call of tools/version/version.h by its name. */
  do(what: string, options?: object): Promise<JsonValue>;
  doSync(what: string, options?: object): JsonValue;
  find(version?: VersionName): Promise<number>;
  findSync(version?: VersionName): number;
  tables(version?: VersionName): Promise<VersionTable[]>;
  tablesSync(version?: VersionName): VersionTable[];
  /** For Table.open; null: the table has no rows. */ address(version?: VersionName, table?: string, database?: string): Promise<string | null>;
  addressSync(version?: VersionName, table?: string, database?: string): string | null;
  /** A complete ordinary file; temporary: remove it after use. */ file(version?: VersionName): Promise<{ path: string; temporary: boolean }>;
  fileSync(version?: VersionName): { path: string; temporary: boolean };
  export(to: string, version?: VersionName, options?: { replace?: boolean }): Promise<null>;
  exportSync(to: string, version?: VersionName, options?: { replace?: boolean }): null;
  /** The file to change; commit makes a version of it. */ work(branch?: string): Promise<string>;
  workSync(branch?: string): string;
  commit(note?: string, options?: { branch?: string; author?: string; complete?: boolean; checkpoint?: boolean }): Promise<{ version: number; changed: boolean }>;
  commitSync(note?: string, options?: { branch?: string; author?: string; complete?: boolean; checkpoint?: boolean }): { version: number; changed: boolean };
  /** The working file is as the newest version again. */ discard(options?: { branch?: string; database?: string; table?: string }): Promise<null>;
  discardSync(options?: { branch?: string; database?: string; table?: string }): null;
  branch(name: string, from?: VersionName): Promise<null>;
  branchSync(name: string, from?: VersionName): null;
  rename(name: string, to: string): Promise<null>;
  renameSync(name: string, to: string): null;
  delete(name: string, options?: { force?: boolean }): Promise<null>;
  deleteSync(name: string, options?: { force?: boolean }): null;
  /** It only takes merges. */ protect(name: string): Promise<null>;
  protectSync(name: string): null;
  unprotect(name: string): Promise<null>;
  unprotectSync(name: string): null;
  close(name: string): Promise<null>;
  closeSync(name: string): null;
  reopen(name: string): Promise<null>;
  reopenSync(name: string): null;
  /** The branch that is meant when none is named. */ switch(name: string): Promise<null>;
  switchSync(name: string): null;
  reset(name: string, from: VersionName, options?: { force?: boolean }): Promise<null>;
  resetSync(name: string, from: VersionName, options?: { force?: boolean }): null;
  label(name: string, version?: VersionName): Promise<null>;
  labelSync(name: string, version?: VersionName): null;
  unlabel(name: string): Promise<null>;
  unlabelSync(name: string): null;
  /** clean never takes it. */ keep(version: VersionName, on?: boolean): Promise<null>;
  keepSync(version: VersionName, on?: boolean): null;
  limits(options: { mostDiffs?: number; mostPercent?: number }): Promise<null>;
  limitsSync(options: { mostDiffs?: number; mostPercent?: number }): null;
  status(branch?: string): Promise<Fact>;
  statusSync(branch?: string): Fact;
  log(version?: VersionName, options?: { most?: number; all?: boolean; table?: string }): Promise<Fact[]>;
  logSync(version?: VersionName, options?: { most?: number; all?: boolean; table?: string }): Fact[];
  show(version?: VersionName): Promise<Fact>;
  showSync(version?: VersionName): Fact;
  branches(): Promise<Fact[]>;
  branchesSync(): Fact[];
  labels(): Promise<Fact[]>;
  labelsSync(): Fact[];
  diff(from: VersionName, to?: VersionName, options?: { work?: string; database?: string; table?: string; rows?: boolean; most?: number }): Promise<{ same: boolean; details: JsonValue }>;
  diffSync(from: VersionName, to?: VersionName, options?: { work?: string; database?: string; table?: string; rows?: boolean; most?: number }): { same: boolean; details: JsonValue };
  /** The version that changed this cell last. */ who(table: string, column: string, row: number, options?: { version?: VersionName; database?: string }): Promise<Fact>;
  whoSync(table: string, column: string, row: number, options?: { version?: VersionName; database?: string }): Fact;
  merge(version: VersionName, into?: string, options?: VersionJoin): Promise<VersionResult>;
  mergeSync(version: VersionName, into?: string, options?: VersionJoin): VersionResult;
  rebase(into?: string, onto?: VersionName, options?: VersionJoin): Promise<VersionResult>;
  rebaseSync(into?: string, onto?: VersionName, options?: VersionJoin): VersionResult;
  pick(version: VersionName, into?: string, options?: VersionJoin): Promise<VersionResult>;
  pickSync(version: VersionName, into?: string, options?: VersionJoin): VersionResult;
  revert(version: VersionName, into?: string, options?: VersionJoin): Promise<VersionResult>;
  revertSync(version: VersionName, into?: string, options?: VersionJoin): VersionResult;
  squash(version: VersionName, into?: string, options?: VersionJoin): Promise<VersionResult>;
  squashSync(version: VersionName, into?: string, options?: VersionJoin): VersionResult;
  conflicts(branch?: string): Promise<{ open: number; conflicts: VersionConflict[] }>;
  conflictsSync(branch?: string): { open: number; conflicts: VersionConflict[] };
  /** How many are left. */ resolve(options: { take?: 'ours' | 'theirs'; value?: string; branch?: string; all?: boolean; n?: number; database?: string; table?: string; column?: string; row?: number }): Promise<number>;
  resolveSync(options: { take?: 'ours' | 'theirs'; value?: string; branch?: string; all?: boolean; n?: number; database?: string; table?: string; column?: string; row?: number }): number;
  finish(branch?: string): Promise<VersionResult>;
  finishSync(branch?: string): VersionResult;
  stop(branch?: string): Promise<null>;
  stopSync(branch?: string): null;
  stash(note?: string, branch?: string): Promise<VersionResult>;
  stashSync(note?: string, branch?: string): VersionResult;
  stashes(): Promise<Fact[]>;
  stashesSync(): Fact[];
  unstash(name?: string, branch?: string): Promise<VersionResult>;
  unstashSync(name?: string, branch?: string): VersionResult;
  unstashDrop(name?: string): Promise<VersionResult>;
  unstashDropSync(name?: string): VersionResult;
  clean(options?: { days?: number; dry?: boolean; deep?: boolean }): Promise<VersionResult>;
  cleanSync(options?: { days?: number; dry?: boolean; deep?: boolean }): VersionResult;
  complete(version: VersionName): Promise<null>;
  completeSync(version: VersionName): null;
  verify(version?: VersionName): Promise<{ bad: number; details: JsonValue }>;
  verifySync(version?: VersionName): { bad: number; details: JsonValue };
  /** The lookup file is lost: made again from the version files. */ rebuild(): Promise<JsonValue>;
  rebuildSync(): JsonValue;
  /** These rows leave every version. */ purge(where: Array<[column: string, op: string, value?: string | number, value2?: string | number]>, options?: { any?: boolean; database?: string; table?: string }): Promise<VersionResult>;
  purgeSync(where: Array<[column: string, op: string, value?: string | number, value2?: string | number]>, options?: { any?: boolean; database?: string; table?: string }): VersionResult;
}
/* ---- a file system inside a file. All options and results: porting/tools/fs/fs.h */
/** A name or a number. */
export type Who = string | number;
export type FileBytes = Uint8Array | string;
export type FilePiece = { start?: number; count?: number };
export type FileRight = 'read' | 'write' | 'append' | 'delete' | 'execute' | 'export' | 'write-acl' | 'audit' | 'read-meta' | 'write-meta' | 'lock' | 'rename' | 'discover' | 'delegate' | 'read-acl' | 'own' | 'all';
export type FileEffect = 'grant' | 'limit' | 'deny';
export type FileReach = 'this' | 'below' | 'both';
export type FileUserKind = 'user' | 'group' | 'role';
export type FileMode = 'linux' | 'mask8' | 'mask16';
export type FileLog = 'read' | 'change' | 'look' | 'must';
/** A name that is no UTF-8 is null, and its bytes are in name64; the same for target. */
export interface FileEntry { id: number; name: string | null; name64?: string; kind: 'folder' | 'file' | 'link' | ''; size: number; mode: FileMode; perm: number; owner: number; group: number; policy: number; mtime_ms: number; names: number; attributes: boolean; versions: boolean; own_grants: boolean; rights: FileRight[]; target?: string | null; target64?: string }
export interface FileVersion { no: number; size: number; by: number; mtime_ms: number; saved_ms: number }
/** Without from_ms and to_ms: always. */
export interface FileRule { id: number; principal: number; by: number; effect: FileEffect; reach: FileReach; rights: FileRight[]; from_ms?: number; to_ms?: number }
export interface FileWhy { rights: FileRight[]; class: string; of_class: FileRight[]; grant: FileRight[]; limit: FileRight[]; deny: FileRight[] }
export interface FileUser { id: number; name: string; kind: FileUserKind | 'everybody'; tenant: number; signin: number; suspended: boolean }
export interface FileTenant { id: number; name: string; suspended: boolean; bytes: number; entries: number; bytes_most: number; entries_most: number }
export type FileReport = Record<'folders' | 'files' | 'links' | 'branches' | 'rows' | 'bytes' | 'blobs' | 'blobs_unused' | 'packed' | 'names' | 'versions' | 'data_files' | 'joined' | 'moved' | 'alike' | 'shared', number>;
export interface FileSystemOptions { read_only?: boolean; /** Who asks; none: the administrator. */ user?: Who; wait_ms?: number; idle_ms?: number; level?: number }
export interface FileSystemNew { mode?: FileMode; perm?: number }
/** The task of FileSystem.care. */
export class Care {
  private constructor();
  readonly id: number;
  state(): Promise<{ rounds: number; code: number; error: string; last: FileReport }>;
  /** Ends it between two steps, and waits for that. */
  stop(): Promise<void>;
}
/** Folders and files in one file, with rights, older versions and tenants. Whoever says `user` must have checked who it is: no password is asked for here. */
export class FileSystem {
  private constructor();
  static make(file: string, options?: FileSystemNew): Promise<void>;
  static makeSync(file: string, options?: FileSystemNew): void;
  static open(file: string, options?: FileSystemOptions): Promise<FileSystem>;
  static openSync(file: string, options?: FileSystemOptions): FileSystem;
  /** A task that looks after the file by itself. every_s 0: once. */
  static care(file: string, options?: { every_s?: number; alike?: boolean; join?: boolean; clean?: boolean; check?: boolean }): Promise<Care>;
  close(): Promise<void>;
  closeSync(): void;
  stat(path: string): Promise<FileEntry>;
  statSync(path: string): FileEntry;
  /** By name, those behind `after`. */
  list(path: string, options?: { after?: string; most?: number }): Promise<FileEntry[]>;
  listSync(path: string, options?: { after?: string; most?: number }): FileEntry[];
  /** A new folder. */
  folder(path: string, options?: { mode?: FileMode; perm?: number }): Promise<void>;
  folderSync(path: string, options?: { mode?: FileMode; perm?: number }): void;
  /** all: a folder with all that is in it. */
  remove(path: string, options?: { all?: boolean }): Promise<void>;
  removeSync(path: string, options?: { all?: boolean }): void;
  move(path: string, to: string, options?: { replace?: boolean }): Promise<void>;
  moveSync(path: string, to: string, options?: { replace?: boolean }): void;
  /** A symbolic link. */
  link(path: string, target: string): Promise<void>;
  linkSync(path: string, target: string): void;
  /** Another name for the same file. */
  name(path: string, to: string): Promise<void>;
  nameSync(path: string, to: string): void;
  time(path: string, mtimeMs: number): Promise<void>;
  timeSync(path: string, mtimeMs: number): void;
  read(path: string, options?: FilePiece): Promise<Uint8Array>;
  readSync(path: string, options?: FilePiece): Uint8Array;
  /** A whole file, new or in place of the old one. */
  put(path: string, data: FileBytes): Promise<void>;
  putSync(path: string, data: FileBytes): void;
  /** A part of a file that is there. */
  write(path: string, start: number, data: FileBytes): Promise<void>;
  writeSync(path: string, start: number, data: FileBytes): void;
  cut(path: string, size: number): Promise<void>;
  cutSync(path: string, size: number): void;
  attrs(path: string): Promise<{ name: string; text: string }[]>;
  attrsSync(path: string): { name: string; text: string }[];
  /** An error when it is not there. */
  attr(path: string, name: string): Promise<Uint8Array>;
  attrSync(path: string, name: string): Uint8Array;
  setAttr(path: string, name: string, data: FileBytes): Promise<void>;
  setAttrSync(path: string, name: string, data: FileBytes): void;
  removeAttr(path: string, name: string): Promise<void>;
  removeAttrSync(path: string, name: string): void;
  versions(path: string): Promise<FileVersion[]>;
  versionsSync(path: string): FileVersion[];
  /** Of each file; 0: none. */
  keepVersions(most: number, gapMs?: number): Promise<void>;
  keepVersionsSync(most: number, gapMs?: number): void;
  /** Its number; 0: the file is empty, which is not kept. */
  saveVersion(path: string): Promise<number>;
  saveVersionSync(path: string): number;
  readVersion(path: string, no: number, options?: FilePiece): Promise<Uint8Array>;
  readVersionSync(path: string, no: number, options?: FilePiece): Uint8Array;
  restoreVersion(path: string, no: number): Promise<void>;
  restoreVersionSync(path: string, no: number): void;
  /** Without a number: all of them. */
  dropVersion(path: string, no?: number): Promise<void>;
  dropVersionSync(path: string, no?: number): void;
  /** mode: "linux", "mask8", "mask16". */
  perm(path: string, mode: FileMode, perm: number): Promise<void>;
  permSync(path: string, mode: FileMode, perm: number): void;
  owner(path: string, owner: Who, group?: Who): Promise<void>;
  ownerSync(path: string, owner: Who, group?: Who): void;
  /** 0: none. */
  policy(path: string, policy: number, options?: { own_grants?: boolean }): Promise<void>;
  policySync(path: string, policy: number, options?: { own_grants?: boolean }): void;
  rules(path: string): Promise<FileRule[]>;
  rulesSync(path: string): FileRule[];
  /** The id of the rule. */
  addRule(path: string, rule: { principal: Who; effect: FileEffect; rights: FileRight[]; reach?: FileReach; from_ms?: number; to_ms?: number }): Promise<number>;
  addRuleSync(path: string, rule: { principal: Who; effect: FileEffect; rights: FileRight[]; reach?: FileReach; from_ms?: number; to_ms?: number }): number;
  removeRule(path: string, id: number): Promise<void>;
  removeRuleSync(path: string, id: number): void;
  /** What somebody may do there, and from where that comes. */
  why(path: string, who?: Who): Promise<FileWhy>;
  whySync(path: string, who?: Who): FileWhy;
  users(): Promise<FileUser[]>;
  usersSync(): FileUser[];
  /** The id. */
  addUser(name: string, options?: { kind?: FileUserKind; tenant?: number; signin?: number }): Promise<number>;
  addUserSync(name: string, options?: { kind?: FileUserKind; tenant?: number; signin?: number }): number;
  suspendUser(who: Who, suspended: boolean): Promise<void>;
  suspendUserSync(who: Who, suspended: boolean): void;
  members(): Promise<{ member: number; of: number; from_ms?: number; to_ms?: number }[]>;
  membersSync(): { member: number; of: number; from_ms?: number; to_ms?: number }[];
  addMember(member: Who, of: Who, options?: { from_ms?: number; to_ms?: number }): Promise<void>;
  addMemberSync(member: Who, of: Who, options?: { from_ms?: number; to_ms?: number }): void;
  removeMember(member: Who, of: Who): Promise<void>;
  removeMemberSync(member: Who, of: Who): void;
  tenants(): Promise<FileTenant[]>;
  tenantsSync(): FileTenant[];
  /** The id. */
  addTenant(name: string, options?: { bytes_most?: number; entries_most?: number }): Promise<number>;
  addTenantSync(name: string, options?: { bytes_most?: number; entries_most?: number }): number;
  limitTenant(id: number, bytesMost: number, entriesMost: number): Promise<void>;
  limitTenantSync(id: number, bytesMost: number, entriesMost: number): void;
  suspendTenant(id: number, suspended: boolean): Promise<void>;
  suspendTenantSync(id: number, suspended: boolean): void;
  removeTenant(id: number): Promise<void>;
  removeTenantSync(id: number): void;
  /** What goes into the audit trail; an empty list: nothing. Without a list: what it is now. */
  log(what?: FileLog[]): Promise<{ what: FileLog[] } | null>;
  logSync(what?: FileLog[]): { what: FileLog[] } | null;
  /** Bytes after which a new data file begins; 0: no new ones. */
  dataFiles(most: number): Promise<void>;
  dataFilesSync(most: number): void;
  /** Code in a folder, kept with the git that the user has installed: { do: 'on' } once, then { do: 'make', folder: '/code' }, 'save', 'log' .. See utils/versioning/external/git/git.h */
  git(ask: { do: string; folder?: string; [key: string]: unknown }): Promise<any>;
  gitSync(ask: { do: string; folder?: string; [key: string]: unknown }): any;
  /** Code in a folder, with the compilers that the user has installed: { do: 'on', name: 'all' } once, then { do: 'trust', folder: '/code' }, 'build', 'test', 'run' .. See utils/versioning/external/code/code.h. The program vcol sets the locks: it has to be named in VCOL_BOX */
  code(ask: { do: string; folder?: string; [key: string]: unknown }): Promise<any>;
  codeSync(ask: { do: string; folder?: string; [key: string]: unknown }): any;
  check(options?: { quick?: boolean }): Promise<FileReport>;
  checkSync(options?: { quick?: boolean }): FileReport;
  /** Gives the room back. */
  clean(): Promise<FileReport>;
  cleanSync(): FileReport;
  join(): Promise<FileReport>;
  joinSync(): FileReport;
  /** What is the same in similar files is kept once. */
  alike(): Promise<FileReport>;
  alikeSync(): FileReport;
  [Symbol.asyncDispose](): Promise<void>;
  [Symbol.dispose](): void;
}

/** differ: how many files of a set allow something else. */
export interface Permissions { permissions: string; name: string | null; bits: number; versions_inside: boolean; signed: boolean; sealed: boolean; files: number; differ: number }
export interface PermissionChange { /** all, readonly, append-only, no-delete, inbox, locked, or letters of rwacduvp. */ to?: string; allow?: string; deny?: string; versionsInside?: boolean; dropVersions?: boolean; now?: boolean; unsign?: boolean }
export function permissions(path: string): Promise<Permissions>;
export function permissionsSync(path: string): Permissions;
export function setPermissions(path: string, change: string | PermissionChange): Promise<Permissions>;
export function setPermissionsSync(path: string, change: string | PermissionChange): Permissions;

export function version(): string;
/** Bits of Capability. */
export function capabilities(): number;
/** The name of a format in Column.formats, such as "png". */
export function formatName(id: number): string;
