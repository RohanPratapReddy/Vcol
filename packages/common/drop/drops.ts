import { Injectable, computed, inject, signal } from '@angular/core';
import { ending, kindOf, plural, size, sum } from '../data';
import { Shell } from '../frame/shell';
import { Page, Use } from '../frame/use';
import { ask } from '../ui/ask';
import { chooseFile } from '../ui/files';
import { VcolError } from '../wire/connection';
import { DESK, dataOf } from '../wire/desk';
import type { Brought } from '../wire/desk';
import { Link, Place, nameOf } from '../wire/link';
import { Given, MOST, ofDrop, ofPicker } from './given';

const PIECE = 1 << 20;
/** What a file is, as the service has seen it. The name alone says nothing for sure. */
type Sort = 'vcol' | 'zip' | 'tar' | 'sqlite' | 'dump' | 'table' | 'view';
/** A copy of a file of this computer. It lies with the service as long as this page lives. */
export interface Held extends Place {
  /** With the folder it came in. */
  readonly name: string;
  readonly size: number;
  readonly sort: Sort;
  readonly group: number;
  /** Of a database as text: the program that wrote it. null: the text does not say it. */
  readonly from?: string | null;
}
interface Note {
  readonly path?: string;
  readonly line?: number;
  readonly error: string;
}
interface Made {
  readonly notes?: readonly Note[];
  readonly tables?: readonly { readonly table: string; readonly rows_read: number; readonly rows_written: number; readonly skipped: boolean; readonly not_carried_over?: readonly { readonly what: string; readonly text: string }[] }[];
  /** So many statements were not run; they lie in a file beside the new one. */
  readonly other_statements?: number;
}
const FROM = [['postgres', 'PostgreSQL'], ['mysql', 'MySQL'], ['sqlite', 'SQLite'], ['mongo', 'MongoDB'], ['redis', 'Redis']] as const;
/** What the service takes, in bytes. */
interface Limits {
  readonly file: number;
  readonly all: number;
  readonly files: number;
  readonly free: number;
}
const PACKED = /\.(zip|tar|tgz|tar\.gz|tar\.zst|tzst)$/i;
const SHEETS = ['csv', 'tsv', 'tab', 'json', 'jsonl', 'ndjson', 'xlsx', 'xlsm', 'parquet'];
/** `is`: what the service saw in it, when it has looked. */
function sortOf(name: string, kind: string, is = ''): Sort {
  if (is === 'vcol' || is === 'zip' || is === 'tar' || is === 'sqlite' || is === 'dump' || is === 'table') return is;
  return is ? 'view' : kind === 'vcol' ? kind : SHEETS.includes(ending(name)) && (kind === 'data' || kind === 'text' || kindOf(name) !== 'text') ? 'table' : 'view';
}
const noteWords = (n: Note): string => `${n.path ?? (n.line ? `line ${n.line}` : '')}${n.path || n.line ? ': ' : ''}${n.error}`;

/** Files of this computer that somebody drops on the window or chooses: copies of them go to the service, and each opens where its kind belongs. */
@Injectable({ providedIn: 'root' })
export class Drops {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly held = signal<readonly Held[]>([]);
  /** Copies that were changed, and are not on this computer yet. */
  readonly changed = signal<ReadonlySet<Held>>(new Set());
  readonly many = computed(() => this.held().length);

  of(at: Place): Held | undefined {
    return this.held().find((h) => h.folder === at.folder && h.path === at.path);
  }

  // ---- in
  async dropped(t: DataTransfer): Promise<void> {
    const given = await this.shell.try(() => ofDrop(t));
    if (given) await this.show(given);
  }
  async choose(folder = false): Promise<void> {
    await this.show(await ofPicker(folder));
  }
  /** What was dropped on the desktop program and is no file of Vcol. */
  async brought(b: Brought): Promise<void> {
    if (b.loose.length) await this.show(b.loose.map((l) => ({ path: l.path, data: dataOf(l) })));
  }
  /** Chooses files, for a window that wants places. */
  async pick(many: boolean): Promise<readonly Place[]> {
    return this.take(await ofPicker(false, many));
  }
  async show(given: readonly Given[]): Promise<void> {
    if (!given.length) return;
    const held = await this.take(given);
    if (!held.length) return;
    const t = this.shell.use()?.takes();
    if (t) {
      const k = await ask(this.shell, held.length === 1 ? nameOf(held[0]!.name) : plural(held.length, 'file'), [`What should be done with ${held.length === 1 ? 'it' : 'them'}?`], [['Cancel'], [t.word], ['Only look', true]]);
      if (k < 1) return this.letGo(held);
      if (k === 1) return void (await this.shell.try(async () => t.run(held)));
    }
    if (held.length === 1) await this.open(held[0]!);
    else this.list();
  }
  /** The bytes go piece by piece, one file after the other. What does not come through is said, the others stay. */
  async take(given: readonly Given[]): Promise<readonly Held[]> {
    if (!given.length) return [];
    const all = sum(given.map((g) => g.data.size));
    const l = await this.shell.try(() => this.link.use<Limits>('drop', NONE, { do: 'limits' }));
    if (!l) return [];
    const big = given.find((g) => g.data.size > l.file);
    const no = given.length > Math.min(MOST, l.files) ? `Up to ${plural(Math.min(MOST, l.files), 'file')} at once` : big ? `${nameOf(big.path)} is larger than ${size(l.file)}` : all > Math.min(l.all, l.free) ? `Together they are ${size(all)}. There is room for ${size(Math.min(l.all, l.free))}` : '';
    if (no) {
      this.shell.say(`${no}. Put them into a folder of the service and open them there`);
      return [];
    }
    const use = this.shell.use()?.id ?? '';
    const what = given.length === 1 ? nameOf(given[0]!.path) : plural(given.length, 'file');
    const out: Held[] = [];
    const bad: string[] = [];
    if (all > 64 * PIECE) this.shell.say(`Reading ${what}, ${size(all)}`);
    const done = await this.shell.try(() =>
      this.shell.job(use, `Read ${what}`, async (stop, on) => {
        let group: number | undefined;
        let sent = 0;
        for (const g of given) {
          try {
            const b = await this.link.use<{ in: number; folder: number; path: string }>('drop', NONE, { do: 'begin', name: g.path, size: g.data.size, ...(group === undefined ? {} : { in: group }) }, { stop });
            group = b.in;
            const at: Place = { folder: b.folder, path: b.path };
            for (let k = 0; k < g.data.size; k += PIECE) {
              const data = new Uint8Array(await g.data.slice(k, Math.min(g.data.size, k + PIECE)).arrayBuffer());
              await this.link.use('drop', at, { do: 'part', at: k }, { data, stop });
              on((sent += data.length), all);
            }
            const e = await this.link.use<{ size: number; is: string; kind?: string; from?: string | null }>('drop', at, { do: 'end' }, { stop });
            out.push({ ...at, name: g.path, size: e.size, sort: sortOf(g.path, e.kind ?? '', e.is), group: b.in, ...(e.is === 'dump' ? { from: e.from ?? null } : {}) });
          } catch (e) {
            if (stop.aborted || (e instanceof VcolError && e.quiet)) throw e;
            bad.push(`${g.path}: ${e instanceof Error ? e.message : String(e)}`);
          }
        }
        return true;
      }),
    );
    if (!done) {
      if (out.length) await this.letGo(out);
      return [];
    }
    this.held.update((h) => [...h, ...out]);
    if (bad.length) await ask(this.shell, `${plural(bad.length, 'file')} could not be read`, more(bad), [['Close', true]]);
    return out;
  }

  // ---- open
  /** All that was brought in, in one page. */
  list(): void {
    const use = this.home();
    void this.shell.try(async () => this.shell.open(new Page(use, 'drops', 'From this computer', (await import('./held-page')).HeldPage)));
  }
  /** The use whose pages have room for files of any kind. */
  private home(): Use {
    return this.shell.joined() ? this.shell.uses()[0]! : (this.shell.use() ?? this.shell.uses()[0]!);
  }
  private use(id: string): Use | undefined {
    return this.shell.uses().find((u) => u.id === id);
  }
  /** A file in a folder of the service that no app has taken. */
  async file(at: Place): Promise<void> {
    await this.shell.try(async () => {
      const name = nameOf(at.path);
      const k = await this.link.viewKind(at);
      const sort: Sort = PACKED.test(name) ? 'zip' : kindOf(name) === 'database' ? 'sqlite' : sortOf(name, k.kind);
      await this.open({ ...at, name, size: 0, sort: sort === 'vcol' ? 'view' : sort, group: 0 });
    });
  }
  /** The versions of a file, whatever it is. */
  async older(at: Place, keep = false): Promise<void> {
    await this.shell.try(async () => (await import('../ver/any')).showVersions(this.shell, this.link, at, keep));
  }
  async open(h: Pick<Held, 'folder' | 'path' | 'name' | 'size' | 'sort' | 'group' | 'from'>): Promise<void> {
    await this.shell.try(async () => {
      switch (h.sort) {
        case 'vcol': return this.vcol(h);
        case 'zip': case 'tar': return this.packed(h);
        case 'sqlite': case 'dump': return this.database(h);
        default: return this.view(h, h.name);
      }
    });
  }
  /** Any file that Vcol did not make, also one that lies in a folder of the service. */
  async view(at: Place, name = nameOf(at.path)): Promise<void> {
    const { openLoose } = await import('./loose');
    await openLoose(this, this.shell, this.link, this.home(), at, name);
  }
  private async vcol(h: Held): Promise<void> {
    const j = this.shell.joined();
    let open = false;
    if (j) open = await j.open(h);
    else for (const u of this.shell.uses()) if ((open = await u.openFile(h))) break;
    if (!open) return this.view(h, h.name);
    this.shell.say(`${nameOf(h.name)} is a copy here. What you change in it is lost with this window, unless you save it to this computer`, 'All copies', () => this.list());
  }
  /** Packed files that lie here as an archive, too. */
  private readonly unpacked = new Set<string>();
  private async packed(h: Held): Promise<void> {
    const u = this.use('archive');
    if (!u) {
      this.shell.say(`${nameOf(h.name)} is a packed file. The archive app shows what is in it`);
      return this.view(h, h.name);
    }
    // a second copy, as an archive of Vcol, beside the first one
    const first = `${nameOf(h.name).replace(PACKED, '')}.vcol`;
    const to = this.of(h) ? { folder: h.folder, path: `${h.path.replace(PACKED, '')}.vcol` } : await chooseFile(this.shell, { title: 'Where should the archive be?', want: 'new', first, end: '.vcol', button: 'Make it' });
    if (!to) return;
    const made = this.unpacked.has(h.path) || (await this.turn('archive', h, to, `Look into ${nameOf(h.name)}`));
    if (this.of(h)) this.unpacked.add(h.path);
    if (made && !(await u.openFile(to))) await this.view(h, h.name);
  }
  private async database(h: Held): Promise<void> {
    const u = this.use('database');
    const name = nameOf(h.name);
    if (!u) {
      this.shell.say(`${name} ${h.sort === 'dump' ? 'holds a database as text' : 'is a database'}. The hub makes a database of Vcol out of it`);
      return this.view(h, h.name);
    }
    const lines = ['A database of Vcol can be made of it: its tables, their columns and all rows. Nothing that is written in it is run.', `${name} on this computer stays as it is.`];
    const k = await ask(this.shell, h.sort === 'dump' ? `${name} holds a database as text` : `${name} is a database of SQLite`, lines, [['Cancel'], [h.sort === 'dump' ? 'Look at the text' : 'Look at the bytes'], ['Make a database ..', true]]);
    if (k === 1) return this.view(h, h.name);
    if (k !== 2) return;
    let kind: string | undefined;
    if (h.sort === 'dump' && !h.from) {
      const a = await ask(this.shell, 'Which program wrote it?', [`${name} does not say it.`], [['Cancel'], ...FROM.map((f) => [f[1]] as [string])]);
      if (a < 1) return;
      kind = FROM[a - 1]![0];
    }
    const to = await chooseFile(this.shell, { title: 'Where should the new database be?', want: 'new', first: `${name.replace(/\.[^.]*$/, '')}.vcol`, end: '.vcol', button: 'Make it' });
    if (to && (await this.turn('database', h, to, `Make a database of ${name}`, kind ? { kind } : {}))) await u.openFile(to);
  }
  /** Another program's file becomes one of Vcol. true: it is there. */
  private async turn(of: 'archive' | 'database', from: Place, to: Place, word: string, extra: Readonly<Record<string, unknown>> = {}): Promise<boolean> {
    this.shell.say(`${word} ..`);
    const r = await this.shell.job(of, word, (stop, on) => this.link.use<Made>(of, from, { do: 'from', ...extra }, { to, stop, on: (p) => on(p.done, p.total) }));
    const notes = (r?.notes ?? []).map(noteWords);
    for (const t of r?.tables ?? []) {
      const out = t.rows_read - t.rows_written;
      if (t.skipped) notes.push(`${t.table}: the whole table is left out`);
      else if (out > 0) notes.push(`${t.table}: ${plural(out, 'row')} left out`);
      for (const n of t.not_carried_over ?? []) notes.push(`${t.table}: ${n.what} ${n.text}`);
    }
    if (r?.other_statements) notes.push(`${plural(r.other_statements, 'statement')} not run. What was left lies as text in ${nameOf(to.path)}.import/other.sql`);
    this.shell.toast.set(null);
    if (notes.length) await ask(this.shell, `${plural(notes.length, 'thing')} stayed behind`, more(notes), [['Close', true]]);
    return true;
  }

  // ---- back to this computer
  wasChanged(at: Place): void {
    const h = this.of(at);
    if (!h) return;
    this.changed.update((c) => new Set(c).add(h));
    this.count();
    this.shell.say(`${nameOf(h.name)} is saved here only. The file on this computer is as it was`, 'Save it there ..', () => void this.back(h));
  }
  /** Writes a copy onto this computer: the browser asks where, or puts it with the downloads. */
  async back(h: Held): Promise<void> {
    const done = await this.shell.try(async () => {
      if (DESK) {
        const to = await chooseFile(this.shell, { title: `Save ${nameOf(h.name)}`, want: 'new', first: nameOf(h.name), button: 'Save' });
        if (!to) return false;
        const { bytes } = await this.link.use<{ bytes: number }>('drop', h, { do: 'keep' }, { to });
        this.shell.say(`${nameOf(to.path)} is saved, ${size(bytes)}`);
        return true;
      }
      const bytes = await this.link.useBytes('file', h, { do: 'read' });
      const url = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
      const a = document.createElement('a');
      a.href = url;
      a.download = nameOf(h.name);
      a.click();
      setTimeout(() => URL.revokeObjectURL(url), 60_000);
      this.shell.say(`${nameOf(h.name)} is with your downloads, ${size(bytes.length)}. The first file is still as it was`);
      return true;
    });
    if (!done) return;
    this.changed.update((c) => new Set([...c].filter((x) => x !== h)));
    this.count();
  }
  /** Looks whether files of Vcol were changed in their own pages, which do not tell. */
  async look(): Promise<void> {
    for (const h of this.held()) {
      if (h.sort !== 'vcol' || this.changed().has(h)) continue;
      const f = await this.link.use<{ size: number; mtime: number }>('file', h, { do: 'facts' }).catch(() => null);
      if (!f) continue;
      const was = this.first.get(h);
      if (was === undefined) this.first.set(h, `${f.size}:${f.mtime}`);
      else if (was !== `${f.size}:${f.mtime}`) this.changed.update((c) => new Set(c).add(h));
    }
    this.count();
  }
  private readonly first = new Map<Held, string>();
  private count(): void {
    this.shell.kept.set(this.changed().size);
  }
  /** The copies go. The files on this computer are not touched. */
  async letGo(held: readonly Held[]): Promise<void> {
    const groups = new Set(held.map((h) => h.group));
    for (const g of groups) {
      if (this.held().some((h) => h.group === g && !held.includes(h))) continue; // others of it are still wanted
      await this.link.use('drop', NONE, { do: 'close', in: g }).catch(() => undefined);
    }
    this.held.update((all) => all.filter((h) => !held.includes(h)));
    this.changed.update((c) => new Set([...c].filter((h) => !held.includes(h))));
    this.count();
  }
}
const NONE: Place = { folder: 0, path: '' };
const more = (lines: readonly string[]): readonly string[] => (lines.length > 12 ? [...lines.slice(0, 12), `and ${lines.length - 12} more`] : lines);
