import { Component, booleanAttribute, computed, effect, inject, input, signal } from '@angular/core';
import { moment, size } from '../data';
import { Drops } from '../drop/drops';
import { Computer, LAST, spotIcon } from '../pc/computer';
import { Shell } from '../frame/shell';
import { DESK, desk } from '../wire/desk';
import { type Spot, besideOf } from '../pc/drives';
import { Link, Place, nameOf, under } from '../wire/link';
import type { Entry } from '../wire/messages';
import { iconOf } from './icon-of';
import { Col, List } from './list';
import { Path } from './parts';
import { Win } from './win';

/** What Vcol makes or reads as tables. */
const MADE = /\.(vcolx?|csv|jsonl|xlsx|sql|redis)$/;
type Want = 'file' | 'folder' | 'new';

/** Where the last file was chosen: the next one often lies beside it. Only for as long as the window is open. */
let last: Place | null = null;

/** Chooses a file, several, a folder, or a name for a new file, below the folders that the service offers. */
@Component({
  selector: 'v-files',
  imports: [Win, List, Path],
  template: `
    <v-win [title]="title()" [width]="720" (closed)="shell.shut()">
      <v-path [of]="ways()" (went)="go($event)" />
      <v-list class="gap" [style]="'height: 340px'" [name]="title()" [rows]="shown()" [cols]="cols()" [icon]="icon" [many]="many()" [(chosen)]="chosen" [none]="busy() ? 'Looking ..' : 'Nothing here.'" (opened)="enter($event)" (keyed)="up($event)" />
      @if (want() === 'new') {
        <label class="line gap"><span class="mut">Name</span><input #box class="field" [style]="'flex: 1'" autocomplete="off" [value]="name()" (input)="name.set(box.value)" /></label>
      }
      @if (there()) {
        <p class="amb gap">There is a file with this name already. It will be replaced only if you say so later.</p>
      }
      <ng-container foot>
        @if (desktop) {
          <button type="button" class="btn" [style]="'margin-right: auto'" (click)="system()">Another folder ..</button>
        }
        @if (!desktop && want() === 'file') {
          <button type="button" class="btn" [style]="'margin-right: auto'" (click)="mine()">From this computer ..</button>
        }
        <button type="button" class="btn" (click)="shell.shut()">Cancel</button>
        <button type="button" class="btn main" [disabled]="!ready()" (click)="take()">{{ button() }}</button>
      </ng-container>
    </v-win>
  `,
})
export class FilesWindow {
  protected readonly shell = inject(Shell);
  private readonly link = inject(Link);
  private readonly drops = inject(Drops);
  private readonly pc = inject(Computer);
  readonly title = input.required<string>();
  readonly want = input<Want>('file');
  readonly many = input(false, { transform: booleanAttribute });
  readonly button = input('Open');
  readonly first = input('');
  readonly end = input('');
  /** Files of every kind, not only those that Vcol makes or reads as tables. */
  readonly every = input(true);
  readonly start = input<Place | null>(null);
  protected readonly desktop = DESK;
  protected readonly at = signal<Place | null>(null);
  protected readonly entries = signal<readonly Entry[]>([]);
  protected readonly busy = signal(false);
  protected readonly chosen = signal<ReadonlySet<Entry>>(new Set());
  protected readonly name = signal('');
  protected readonly icon = (e: Entry) => {
    const s = this.at() ? undefined : this.spotOf(e);
    return s ? spotIcon(s) : e.folder ? ('folder' as const) : iconOf(e.path);
  };
  /** The rows of the first list, by what they stand for: two drives may have one name. */
  private readonly tops = computed(() => {
    const there = new Set(this.pc.spots().map((s) => s.no));
    // the folders that the person added themselves come first
    const own = this.link.folders().flatMap((name, no): Spot[] => (there.has(no) ? [] : [{ no, name, kind: 'folder', as: '', system: '', size: 0, free: 0, read_only: false, state: 'here' }]));
    return new Map([...own, ...this.pc.spots()].map((s): [Entry, Spot] => [{ path: s.name, folder: true, size: s.kind === 'place' ? 0 : s.free, mtime: 0 }, s]));
  });
  private readonly spotOf = (e: Entry) => this.tops().get(e);
  private readonly inside: readonly Col<Entry>[] = [
    { title: 'Name', text: (e) => nameOf(e.path), order: (a, b) => a.path.localeCompare(b.path), grow: 3 },
    { title: 'Size', text: (e) => (e.folder ? '' : size(e.size)), width: 110, right: true, look: 'num', order: (a, b) => a.size - b.size },
    { title: 'Changed', text: (e) => moment(e.mtime), width: 170, look: 'mut', order: (a, b) => a.mtime - b.mtime },
  ];
  private readonly outside: readonly Col<Entry>[] = [
    { title: 'Name', text: (e) => e.path, grow: 3 },
    { title: 'Free', text: (e) => (e.size ? size(e.size) : ''), width: 110, right: true, look: 'num' },
  ];
  protected readonly cols = computed(() => (this.at() ? this.inside : this.outside));
  protected readonly ways = computed(() => {
    const a = this.at();
    return a ? ['This computer', this.link.folderName(a.folder), ...(a.path ? a.path.split('/') : [])] : ['This computer'];
  });
  protected readonly shown = computed(() => {
    if (!this.at()) return [...this.tops().keys()];
    // what belongs to the versions of these files is no file to choose
    const no = besideOf(this.entries().map((e) => nameOf(e.path)));
    const list = this.entries().filter((e) => !no.has(nameOf(e.path)));
    const seen = this.want() === 'folder' ? list.filter((e) => e.folder) : this.end() ? list.filter((e) => e.folder || e.path.endsWith(this.end())) : list;
    return [...seen].sort((a, b) => Number(b.folder) - Number(a.folder) || a.path.localeCompare(b.path, 'en', { numeric: true }));
  });
  protected readonly there = computed(() => this.want() === 'new' && this.entries().some((e) => nameOf(e.path) === this.full()));
  protected readonly ready = computed(() => {
    if (!this.at()) return false;
    if (this.want() === 'folder') return true;
    if (this.want() === 'new') return !!this.name().trim() && !/[/\\]/.test(this.name());
    return [...this.chosen()].some((e) => !e.folder);
  });

  private begun = false;

  constructor() {
    effect(() => this.name.set(this.first()));
    effect(() => {
      const tops = [...this.tops().values()];
      const one = tops.length === 1 ? { folder: tops[0]!.no, path: '' } : null;
      const s = this.start() ?? (last && (last.folder > LAST || tops.some((t) => t.no === last!.folder)) ? last : one);
      // the drives may answer while somebody is in a folder already
      if (this.begun || (!s && !tops.length)) return;
      this.begun = true;
      this.at.set(s);
    });
    effect((clean) => {
      const a = this.at();
      this.chosen.set(new Set());
      this.entries.set([]);
      if (!a) return;
      let over = false;
      clean(() => (over = true));
      this.busy.set(true);
      const again = a === last;
      void (again ? this.read(a).catch(() => null) : this.shell.try(() => this.read(a))).then((e) => {
        if (over) return;
        this.busy.set(false);
        if (e) this.entries.set(e);
        else if (again) this.at.set((last = null)); // that folder is gone
      });
    });
  }

  private async read(a: Place): Promise<readonly Entry[]> {
    if (!this.pc.knows('list') || !this.pc.spots().some((s) => s.no === a.folder)) return this.link.list(a.folder, a.path, this.every() ? 'every' : true);
    let all: readonly Entry[] = [];
    await this.pc.list(a, false, new AbortController().signal, (l) => (all = l.filter((t) => t.kind === 'folder' || (t.kind === 'file' && (this.every() || MADE.test(t.name)))).map((t) => ({ path: t.path, folder: t.kind === 'folder', size: t.size, mtime: t.mtime }))));
    return all;
  }
  private full(): string {
    const n = this.name().trim();
    return this.end() && !n.endsWith(this.end()) ? n + this.end() : n;
  }
  protected enter(e: Entry): void {
    if (!this.at()) this.at.set({ folder: this.spotOf(e)!.no, path: '' });
    else if (e.folder) this.at.set({ folder: this.at()!.folder, path: e.path });
    else if (this.want() === 'file') this.take();
    else if (this.want() === 'new') this.name.set(nameOf(e.path));
  }
  protected go(k: number): void {
    const a = this.at();
    if (!k || !a) return this.at.set(null);
    this.at.set({ folder: a.folder, path: a.path.split('/').slice(0, k - 1).join('/') });
  }
  protected up(e: KeyboardEvent): void {
    if (e.key === 'Backspace') this.go(this.ways().length - 2);
  }
  protected take(): void {
    const a = this.at();
    if (!a || !this.ready()) return;
    last = a;
    if (this.want() === 'folder') {
      const one = [...this.chosen()][0];
      this.shell.shut([one ? { folder: a.folder, path: one.path } : a]);
    } else if (this.want() === 'new') this.shell.shut([{ folder: a.folder, path: under(a.path, this.full()) }]);
    else this.shell.shut([...this.chosen()].filter((e) => !e.folder).map((e) => ({ folder: a.folder, path: e.path })));
  }
  /** Files that lie in no folder of the service: copies of them. */
  protected async mine(): Promise<void> {
    const all = await this.drops.pick(this.many());
    if (all.length) this.shell.shut(all);
  }
  /** The window of the system: a folder that was not offered yet, or files. */
  protected async system(): Promise<void> {
    const b = await this.shell.try(() => (this.want() === 'file' ? desk.files() : desk.folder()));
    if (!b) return;
    this.link.folders.set(b.folders);
    if (b.problem) this.shell.say(b.problem);
    if (this.want() === 'file' && b.files.length) this.shell.shut(b.files.map((f) => ({ folder: f.folder, path: f.path })));
    else if (b.folder !== null) this.at.set({ folder: b.folder, path: '' });
  }
}

export interface FilesAsk {
  readonly title: string;
  readonly want?: Want;
  readonly many?: boolean;
  readonly button?: string;
  /** Of a new file: the name that stands there first. */
  readonly first?: string;
  /** How its name has to end. */
  readonly end?: string;
  /** false: only files that Vcol makes or reads as tables. */
  readonly every?: boolean;
  readonly start?: Place | null;
}
export async function chooseFiles(shell: Shell, o: FilesAsk): Promise<readonly Place[]> {
  return (await shell.window<readonly Place[]>(FilesWindow, { ...o })) ?? [];
}
export async function chooseFile(shell: Shell, o: FilesAsk): Promise<Place | undefined> {
  return (await chooseFiles(shell, o))[0];
}
