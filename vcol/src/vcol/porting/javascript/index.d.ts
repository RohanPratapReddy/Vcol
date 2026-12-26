/* index.d.ts: the types of index.js for TypeScript. The enums are objects that tsport.c makes; their numbers stand in the headers of C, so none is written here.
 * Where a call is there as name() and nameSync(), the first gives a promise and leaves the thread free, the second waits. */

/** A comparison of Table.filter. */
export enum Op { Eq, Ne, Lt, Le, Gt, Ge, Between, IsNull, IsNotNull, Prefix }
/** What a Writer does with its rows. */
export enum WriteMode { New, Append, Upsert, Update, Delete }
export enum SqlStyle { Postgres, MySQL, SQLite }
/** When changes of Redis commands are written. Each: every command is a commit; Always: answers come after their commit; EverySec: a crash takes the last second; No: by flush and close. */
export enum RedisSync { Each, Always, EverySec, No }
export enum ErrorCode { Argument, NotFound, Exists, Permission, IO, Busy, Full, Corrupt, Schema, Data, Limit, Conflict, Fenced, Unsupported, Other }
/** The bits of capabilities(). */
export enum Capability { Zstd, Lzma, Gsrvq, TimeTree, Url, Fec, Ed25519, AppendColumns, Arrow, VirtualIO, SimdX86, Text, Jpeg }

export class VcolError extends Error {
  readonly code: ErrorCode;
  /** The name of the code in C, such as "corrupt". */
  readonly kind: string;
  /** The answer of MongoDB, which is there after an error too. */
  readonly reply?: string;
  /** Another program holds the lock, or too much data of other calls is waiting in memory: the same call may work later. */
  readonly busy: boolean;
  /** Another writer changed the same rows: begin again. */
  readonly conflict: boolean;
}
/** An answer of Redis that begins with -, such as WRONGTYPE. */
export class RedisError extends Error {}

/* ---- columns */

export type NumberArray = Int8Array | Int16Array | Int32Array | BigInt64Array | Uint8Array | Uint16Array | Uint32Array | BigUint64Array | Float32Array | Float64Array;
export type Element = 'i8' | 'i16' | 'i32' | 'i64' | 'u8' | 'u16' | 'u32' | 'u64' | 'f16' | 'f32' | 'f64' | 'bool';
export type DateUnit = 'Y' | 'M' | 'W' | 'D' | 'h' | 'm' | 's' | 'ms' | 'us' | 'ns';
export type ColumnKind = 'number' | 'datetime' | 'decimal' | 'char' | 'labels' | 'text' | 'json' | 'table' | 'file' | 'array' | 'clips';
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
  | { kind: 'file'; values: Maybe<Uint8Array>; media?: 'image' | 'audio' | 'video' }
  | ({ kind: 'array'; media?: 'image' | 'video' | 'audio' | 'vector' | 'matrix' | 'tensor'; valid?: Uint8Array } & ArraySpec)
  | { kind: 'clips'; video: ArraySpec; audio: ArraySpec; fps?: number; sampleRate?: number; valid?: Uint8Array };
/** Arrays back to back: with one shape for all rows, or with `dimensions` numbers for each row in shapes (zeros, and no values, for a null). */
export type ArraySpec = { values: NumberArray; element?: Element; maxRmse?: number; similarity?: number } & ({ shape: ArrayLike<number> } | { shapes: ArrayLike<number>; dimensions: number });
/** What can be written. An array gets its kind from its first value: string: text, number: f64, bigint: i64, boolean: bool, Date: datetime in ms, object: json. Whole numbers
 *  of JavaScript cannot be told from others, so they need a typed array or {kind: "i32", values}. */
export type ColumnInput = Column | ColumnSpec | NumberArray | Maybe<string> | Maybe<number> | Maybe<bigint> | Maybe<boolean> | Maybe<Date> | Maybe<Uint8Array> | Maybe<object>;
export type Columns = Record<string, ColumnInput> | Array<Column | (ColumnSpec & { name: string })>;
export type Rows = Iterable<number | bigint> | BigUint64Array;
export type RowNumbers = Float64Array;

/* ---- tables */

export interface TableColumn { name: string; type: string; dtype: number; group: number; segments: number; width: number; nulls: number; hashDirectory: boolean; timeTree: boolean }
export interface TableStats { fileBytes: number; logicalBytes: number; rows: number; fecBytes: number; columns: number; segments: number; groups: number; container: boolean; fec: boolean }
/** The name of a column or its number. */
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
}
export interface Batch { columns: Record<string, Column>; /** Their numbers in the table. */ rows: RowNumbers }

export class Table {
  private constructor();
  static open(path: string, options?: { version?: number }): Promise<Table>;
  static openSync(path: string, options?: { version?: number }): Table;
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
export type SafeTable = Table & { /** The fingerprint of the key that signed. */ readonly signedBy: string | null; readonly signed: Record<string, string> };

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
  /** Columns that get a directory for fast finding of equal values. */ hashDirectory?: string[];
  /** 0 to 50 percent of redundancy for repairs. */ fecPercent?: number;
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
export interface SqlOptions { /** Postgres if it is not said. */ style?: SqlStyle; /** Ends the command. */ signal?: AbortSignal }
export class Database {
  private constructor();
  static open(path: string, options?: DatabaseOptions): Promise<Database>;
  static openSync(path: string, options?: DatabaseOptions): Database;
  /** One command. Values belong into params ($1 or ?, as the style has it), never into the text. */
  exec<R extends SqlValue[] = SqlValue[]>(sql: string, params?: SqlParameter[], options?: SqlOptions): Promise<SqlResult<R>>;
  execSync<R extends SqlValue[] = SqlValue[]>(sql: string, params?: SqlParameter[], options?: { style?: SqlStyle }): SqlResult<R>;
  /** The rows of a large answer one by one. */
  query<R extends SqlValue[] = SqlValue[]>(sql: string, params?: SqlParameter[], options?: SqlOptions): AsyncGenerator<R, void, void>;
  /** One command of MongoDB, such as {find: "orders", filter: {}}. */
  mongo(command: object | string, options?: { signal?: AbortSignal }): Promise<JsonValue>;
  mongoSync(command: object | string): JsonValue;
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
  /** Takes the file for Redis commands until that is closed. memory: for decoded values, 0: 256 MiB. */
  redis(options?: { sync?: RedisSync; memory?: number }): Promise<Redis>;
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

/* ---- Redis */

export type RedisWord = string | number | bigint | Uint8Array;
export type RedisValue<B = string> = null | string | number | bigint | boolean | B | RedisError | RedisValue<B>[] | Map<unknown, RedisValue<B>>;
export class Redis {
  private constructor();
  connect(): RedisSession;
  flush(): Promise<void>;
  /** Ends commands that wait, writes, closes all sessions and gives the Database back. If it cannot write, everything stays open. */
  close(): Promise<void>;
  [Symbol.asyncDispose](): Promise<void>;
}
/** SELECT, MULTI, WATCH and SUBSCRIBE belong to one session. A command that waits needs a thread of the pool of Node (UV_THREADPOOL_SIZE) meanwhile. */
export class RedisSession {
  private constructor();
  /** An error answer is thrown as a RedisError; inside of a list it stays a value. */
  run(...words: RedisWord[]): Promise<RedisValue>;
  /** Values as bytes. */
  runBytes(...words: RedisWord[]): Promise<RedisValue<Uint8Array>>;
  /** The messages of channels that came in since. */
  messages(): Promise<RedisValue[]>;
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
  path?: string; database?: string; table?: string; sql?: string; style?: 'postgres' | 'mysql' | 'sqlite'; params?: unknown[]; command?: object;
  columns?: string[]; start?: number; count?: number; version?: number; deep?: boolean; rows?: object[] | number[]; from?: string; to?: string; key?: string; password?: string;
  percent?: number; fix?: boolean; replace?: boolean; kind?: string; target?: string; tables?: string[]; strict?: boolean;
  level?: number; versioned?: boolean; label?: string; keepDays?: number; scope?: string;
  /** Of the task "archive": pack, unpack, list, .. Its other options stand in porting/archiveport.h. */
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
export interface ArchiveInfo { files: number; folders: number; contents: number; groups: number; bytes: number; size: number; index: number; dead: number; above: number; encrypted: boolean }
/** 0: the limits of the library, -1: none. */
export interface ArchiveLimits { threads?: number; maxTotal?: number; maxFile?: number; maxFiles?: number; maxMemory?: number }
export interface ArchivePack extends ArchiveLimits { owners?: boolean; xattr?: boolean; sha256?: boolean; /** Packed files inside, such as zip and png, are not opened. */ keepPacked?: boolean; cores?: number; group?: number }
export interface ArchiveOpen extends ArchiveLimits { /** For changes too. */ write?: boolean; purgeNow?: boolean; idleMs?: number; waitMs?: number; cache?: number }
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

export function version(): string;
/** Bits of Capability. */
export function capabilities(): number;
/** The name of a format in Column.formats, such as "png". */
export function formatName(id: number): string;
