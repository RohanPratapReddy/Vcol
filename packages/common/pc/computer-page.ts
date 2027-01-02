import { Component, DestroyRef, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { byName, ending, kindOf, moment, plural, size, sum } from '../data';
import { LendSide } from '../frame/lend';
import { Shell } from '../frame/shell';
import { Page, Use } from '../frame/use';
import { Col, List } from '../ui/list';
import type { MenuItem } from '../ui/menu';
import { Kv, Path, Tick } from '../ui/parts';
import { chooseFile } from '../ui/files';
import { Link, Place, nameOf } from '../wire/link';
import { Computer, thingIcon } from './computer';
import { Copying } from './copy';
import { CopyGoing } from './copy-going';
import { At, Thing, besideOf } from './drives';
import { ComputerPlaces } from './places';

/** Where the page is, and where it was before. */
export class Where {
  readonly now = signal<At | null>(null);
  private was: (At | null)[] = [];
  constructor(at: At | null) {
    this.now.set(at);
  }
  go(at: At | null): void {
    const a = this.now();
    if (a?.folder === at?.folder && a?.path === at?.path) return;
    this.was.push(a);
    this.now.set(at);
  }
  /** The same place by its real name. */
  is(at: At): void {
    this.now.set(at);
  }
  back(): void {
    const at = this.was.pop();
    if (at !== undefined) this.now.set(at);
  }
}
interface Info {
  readonly kind?: Thing['kind'];
  /** Of a link: where it leads. */
  readonly at?: At;
  readonly made_ms?: number;
  readonly opened_ms?: number;
  readonly disk_size?: number;
  readonly names?: number;
  readonly owner?: string;
  readonly rights?: string;
  readonly from_internet?: boolean;
  readonly streams?: readonly string[];
}
interface Large {
  readonly files: number;
  readonly folders: number;
  readonly bytes: number;
  readonly not_read: number;
}
const WORDS = { picture: 'picture', sound: 'sound', film: 'film', table: 'table', text: 'text', markdown: 'text', document: 'document', pdf: 'PDF', slides: 'slides', sheet: 'spreadsheet', program: 'program', packed: 'packed files', vcol: 'file of Vcol', database: 'database', other: '' } as const;
const what = (t: Thing): string => (t.kind === 'folder' ? 'folder' : t.kind === 'link' ? 'link' : t.kind === 'other' ? 'device' : WORDS[kindOf(t.name)] || (ending(t.name) ? `.${ending(t.name)}` : 'file'));
const first = (a: Thing, b: Thing): number => Number(b.kind === 'folder') - Number(a.kind === 'folder');

/** Folders and files of this computer, in every app. */
@Component({
  selector: 'v-computer-page',
  imports: [List, Kv, LendSide, Path, Tick, ComputerPlaces, CopyGoing],
  host: { class: 'sheet', '[style.height.%]': '100', '(keydown)': 'key($event)' },
  template: `
    @if (!at().now()) {
      <div class="body"><v-computer-places [use]="use()" /></div>
    } @else {
      <div class="body" [style]="'display: flex; flex-direction: column; padding-bottom: 0'">
        <div class="head" [style]="'margin-bottom: 10px'">
          <v-path [style]="'flex: 1; min-width: 0'" [of]="ways()" (went)="up($event)" />
          <input #t class="field" [style]="'width: 190px'" type="search" placeholder="Filter by name" aria-label="Filter these files" [value]="text()" (input)="text.set(t.value)" />
        </div>
        <div class="line" [style]="'flex: none; gap: 24px; margin-bottom: 10px'">
          @if (pc.knows('list') || beside().size) {
            <v-tick [(value)]="hidden">hidden files, too</v-tick>
          }
          @if (use().own) {
            <v-tick [(value)]="mine">only files for {{ use().word }}</v-tick>
          }
          @if (pc.knows('may') && pc.whole()) {
            <span [style]="'flex: 1'"></span>
            <div class="seg" role="group" aria-label="What may be done with files on this computer">
              <button type="button" [attr.aria-pressed]="!pc.change()" (click)="pc.may(false)">Look</button>
              <button type="button" [attr.aria-pressed]="pc.change()" (click)="pc.may(true)">Change</button>
            </div>
          }
        </div>
        @if (problem(); as p) {
          <div class="note" role="alert"><b>This folder cannot be shown</b><span>{{ p }}</span></div>
        } @else {
          <v-list [style]="'flex: 1; min-height: 0'" name="Files and folders" [rows]="shown()" [cols]="cols" [icon]="icon" [iconLook]="look" [many]="true" [(chosen)]="chosen" [none]="busy() ? 'Looking ..' : text() || mine() ? 'Nothing here fits.' : 'This folder is empty.'" (opened)="enter($event)" (menu)="shell.menu($event.event, menu($event.row))" (keyed)="other($event)" />
        }
      </div>
      <v-copy-going [style]="'display: block; flex: none; padding: 0 24px'" />
      <div class="foot">
        <span class="said">{{ said() }}</span>
        @for (d of does(); track d.word) {
          <button type="button" class="btn" (click)="d.run()">{{ d.word }}</button>
        }
        <button type="button" class="btn main" [disabled]="!one()" (click)="enter(one()!)">Open</button>
      </div>
      <ng-template [vSide]="one() ? 'Details' : ''">
        @if (one(); as o) {
          <section class="part"><h3 class="lines">{{ o.name }}</h3><v-kv [of]="facts()" /></section>
          @if (o.cloud) {
            <section class="part"><p>It lies in a cloud and is fetched when you open it.</p></section>
          }
          @if (o.link) {
            <section class="part"><h3>Leads to</h3><p class="lines">{{ o.link }}</p></section>
          }
          @if (info()?.from_internet) {
            <section class="part"><p class="amb">It came from the internet. Open it only when you know from whom.</p></section>
          }
          @if (o.kind === 'folder' && pc.knows('size')) {
            <section class="part"><h3>How large is it?</h3>
              @if (large(); as l) {
                <v-kv [of]="[['Files', plural(l.files, 'file')], ['Folders', plural(l.folders, 'folder')], ['Together', size(l.bytes)]]" />
                @if (l.not_read) {
                  <p class="small">{{ plural(l.not_read, 'folder') }} could not be read by this account.</p>
                }
              } @else {
                <button type="button" class="link" [disabled]="counting()" (click)="count()">{{ counting() ? 'Counting ..' : 'Count it' }}</button>
              }
            </section>
          }
        }
      </ng-template>
    }
  `,
})
export class ComputerPage {
  private readonly page = inject(Page);
  private readonly link = inject(Link);
  protected readonly shell = inject(Shell);
  protected readonly pc = inject(Computer);
  private readonly copying = inject(Copying);
  readonly use = input.required<Use>();
  readonly at = input.required<Where>();
  protected readonly plural = plural;
  protected readonly size = size;
  protected readonly icon = thingIcon;
  protected readonly look = (t: Thing): string => (t.hidden || !t.may && this.pc.knows('list') ? 'mut' : t.kind === 'folder' ? 'ink' : '');
  protected readonly text = signal('');
  protected readonly hidden = signal(false);
  /** Off at the beginning: nobody should think that files are missing. */
  protected readonly mine = signal(false);
  protected readonly things = signal<readonly Thing[]>([]);
  protected readonly chosen = signal<ReadonlySet<Thing>>(new Set());
  protected readonly busy = signal(false);
  protected readonly problem = signal('');
  protected readonly info = signal<Info | null>(null);
  protected readonly large = signal<Large | null>(null);
  protected readonly counting = signal(false);
  private readonly again = signal(0);
  protected readonly cols: readonly Col<Thing>[] = [
    { title: 'Name', grow: 4, text: (t) => t.name, order: (a, b) => first(a, b) || byName(a, b) },
    { title: 'Size', width: 100, right: true, look: 'num', text: (t) => (t.kind === 'file' ? size(t.size) : ''), order: (a, b) => first(a, b) || a.size - b.size },
    { title: 'What it is', width: 130, look: 'mut', text: (t) => (t.cloud ? `${what(t)}, in a cloud` : what(t)), order: (a, b) => first(a, b) || what(a).localeCompare(what(b)) },
    { title: 'Changed', width: 160, look: 'mut', text: (t) => moment(t.mtime), order: (a, b) => a.mtime - b.mtime },
  ];
  private readonly parts = computed(() => this.at().now()?.path.split('/').filter(Boolean) ?? []);
  protected readonly ways = computed(() => ['This computer', this.pc.nameOf(this.at().now()?.folder ?? -1), ...this.parts()]);
  /** Folders and lists with the versions of these files: hidden like other hidden files. */
  protected readonly beside = computed(() => besideOf(this.things().map((t) => t.name)));
  protected readonly shown = computed(() => {
    const t = this.text().trim().toLowerCase();
    const own = this.mine() ? this.use().own : null;
    const no = this.hidden() ? null : this.beside();
    return this.things().filter((x) => !no?.has(x.name) && (!t || x.name.toLowerCase().includes(t)) && (!own || x.kind === 'folder' || own(x.name))).sort((a, b) => first(a, b) || byName(a, b));
  });
  protected readonly one = computed(() => (this.chosen().size === 1 ? [...this.chosen()][0]! : null));
  protected readonly does = computed(() => {
    const p = this.picked();
    const older = this.shell.older;
    return [...this.use().handles(p), ...(this.copying.can() && p.length ? [{ word: 'Copy to ..', icon: 'copy' as const, run: () => this.copyTo() }] : []), ...(older && p.length === 1 && p[0]!.file ? [{ word: 'Versions ..', icon: 'clock' as const, run: () => older(p[0]!.at) }] : [])];
  });
  protected readonly said = computed(() => {
    const c = [...this.chosen()];
    if (c.length) return `${plural(c.length, 'thing')} chosen${c.some((x) => x.kind === 'file') ? `, ${size(sum(c.map((x) => x.size)))}` : ''}`;
    const n = this.shown().filter((x) => x.kind === 'folder').length;
    return `${plural(n, 'folder')}, ${plural(this.shown().length - n, 'file')}${this.busy() ? ', looking ..' : ''}`;
  });
  protected readonly facts = computed(() => {
    const o = this.one()!;
    const i = this.info();
    const out: [string, string][] = [['What it is', what(o)]];
    if (o.kind === 'file') out.push(['Size', size(o.size)]);
    if (o.mtime) out.push(['Changed', moment(o.mtime)]);
    if (i?.made_ms) out.push(['Made', moment(i.made_ms)]);
    if (i?.opened_ms) out.push(['Last opened', moment(i.opened_ms)]);
    if (i?.disk_size && o.kind === 'file') out.push(['On the disk', size(i.disk_size)]);
    if (i?.owner) out.push(['Belongs to', i.owner]);
    if (i?.rights) out.push(['Rights', i.rights]);
    if ((i?.names ?? 1) > 1) out.push(['Names it has', String(i!.names)]);
    if (this.pc.knows('list')) out.push(['You may', o.may === 'rw' ? 'read and write' : o.may ? 'read' : 'nothing']);
    return out;
  });

  constructor() {
    effect((clean) => {
      const at = this.at().now();
      const hidden = this.hidden();
      this.again();
      const stop = new AbortController();
      clean(() => stop.abort());
      untracked(() => {
        this.page.title.set(at ? (this.parts().at(-1) ?? this.pc.nameOf(at.folder)) : 'This computer');
        this.things.set([]);
        this.chosen.set(new Set());
        this.problem.set('');
        this.busy.set(!!at);
        if (!at) return;
        this.pc.list(at, hidden, stop.signal, (all, more) => {
          this.things.set(all);
          this.busy.set(more);
        }, (to) => this.at().is(to)).catch((e: unknown) => {
          if (stop.signal.aborted) return;
          this.busy.set(false);
          this.problem.set(e instanceof Error ? e.message : String(e));
        });
      });
    });
    // other programs may have changed something meanwhile. The list stays until the new one is there
    const back = (): void => {
      const at = this.at().now();
      if (!at || this.busy() || this.shell.now() !== this.page) return;
      void this.pc.list(at, this.hidden(), new AbortController().signal, (all, more) => {
        if (more || this.at().now() !== at) return;
        const was = new Set([...this.chosen()].map((t) => t.path));
        this.things.set(all);
        this.chosen.set(new Set(all.filter((t) => was.has(t.path))));
      }).catch(() => undefined);
    };
    addEventListener('focus', back);
    inject(DestroyRef).onDestroy(() => removeEventListener('focus', back));
    effect(() => {
      this.copying.done();
      if (this.shell.now() === this.page) untracked(back);
    });
    effect(() => {
      this.at().now();
      untracked(() => this.text.set(''));
    });
    effect((clean) => {
      const o = this.one();
      const at = this.at().now();
      this.info.set(null);
      this.large.set(null);
      if (!o || !at || !this.pc.knows('info')) return;
      const stop = new AbortController();
      // not for every row that one only passes with the arrows
      const t = setTimeout(() => void this.link.use<Info>('pc', { folder: at.folder, path: o.path }, { do: 'info' }, { stop: stop.signal }).then((i) => stop.signal.aborted || this.info.set(i), () => undefined), 150);
      clean(() => {
        clearTimeout(t);
        stop.abort();
      });
    });
    effect(() => {
      if (this.shell.now() === this.page) this.page.use.status.set(this.at().now() ? (this.pc.change() ? 'These are the files themselves. What you save here counts at once' : 'Shown by the system of this computer. Nothing is changed by looking') : 'Choose where to look');
    });
  }
  private place(t: Thing): Place {
    return { folder: this.at().now()!.folder, path: t.path };
  }
  private readonly picked = computed(() => (this.at().now() ? [...this.chosen()].map((t) => ({ at: this.place(t), name: t.name, folder: t.kind === 'folder', file: t.kind === 'file' })) : []));
  protected enter(t: Thing): void {
    if (t.kind === 'folder') this.at().go(this.place(t));
    else if (t.kind === 'file') void this.pc.open(this.use(), this.place(t));
    else if (t.kind === 'link' && this.pc.knows('info')) void this.follow(t);
    else this.shell.say(t.kind === 'link' ? this.leads(t) : `${t.name} is a device, not a file`);
  }
  private readonly leads = (t: Thing): string => `${t.name} leads to ${t.link || 'another place'}, which cannot be opened from here`;
  private async follow(t: Thing): Promise<void> {
    await this.shell.try(async () => {
      const { at } = await this.link.use<Info>('pc', this.place(t), { do: 'info' });
      const is = at && (await this.link.use<Info>('pc', at, { do: 'info' }));
      if (is?.kind === 'folder') this.at().go(at!);
      else if (is?.kind === 'file') await this.pc.open(this.use(), at!);
      else this.shell.say(this.leads(t));
    });
  }
  protected up(k: number): void {
    const a = this.at().now()!;
    this.at().go(k ? { folder: a.folder, path: this.parts().slice(0, k - 1).join('/') } : null);
  }
  protected menu(t: Thing): readonly MenuItem[] {
    return [
      { label: 'Open', note: 'Enter', icon: 'open', run: () => this.enter(t) },
      ...this.does().map((d, k): MenuItem => ({ label: d.word, icon: d.icon, line: !k, run: () => d.run() })),
      ...(this.copying.can() ? [{ label: 'Copy', note: 'Ctrl C', icon: 'copy', line: true, run: () => this.hold() } as MenuItem, { label: 'Put here what was copied', note: 'Ctrl V', icon: 'into', run: this.copying.held() ? () => this.put() : null } as MenuItem] : []),
      { label: 'Look again', note: 'F5', icon: 'refresh', line: true, run: () => this.again.update((n) => n + 1) },
    ];
  }
  protected other(e: KeyboardEvent): void {
    if (e.key === 'Backspace') this.up(this.ways().length - 2);
  }
  private from(): { readonly from: At; readonly names: readonly string[]; readonly files?: number } {
    const all = [...this.chosen()];
    return { from: this.at().now()!, names: all.map((t) => nameOf(t.path)), ...(all.every((t) => t.kind === 'file') ? { files: all.length } : {}) };
  }
  private async copyTo(): Promise<void> {
    const w = this.from();
    const to = await chooseFile(this.shell, { title: `Copy ${w.names.length === 1 ? w.names[0] : plural(w.names.length, 'thing')} to`, want: 'folder', button: 'Copy here' });
    if (to) await this.copying.start(this.use().id, { ...w, to, called: this.called(to) });
  }
  private readonly called = (at: At): string => nameOf(at.path) || this.pc.nameOf(at.folder);
  private hold(): void {
    this.copying.hold(this.from());
  }
  private async put(): Promise<void> {
    const at = this.at().now();
    const h = this.copying.held();
    if (at && h) await this.copying.start(this.use().id, { ...h, to: at, called: this.called(at) });
  }
  protected key(e: KeyboardEvent): void {
    const k = (e.ctrlKey || e.metaKey) && !e.shiftKey && this.copying.can() && (e.target as HTMLElement).getAttribute('role') === 'grid' ? e.key.toLowerCase() : '';
    if (k === 'c' && this.chosen().size) this.hold();
    else if (k === 'v' && this.copying.held()) void this.put();
    else if (e.altKey && e.key === 'ArrowLeft') this.at().back();
    else if (e.altKey && e.key === 'ArrowUp' && this.at().now()) this.up(this.ways().length - 2);
    else if (e.key === 'F5') this.again.update((n) => n + 1);
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
  protected async count(): Promise<void> {
    const o = this.one()!;
    this.counting.set(true);
    const l = await this.shell.try(() => this.shell.job(this.use().id, `Count ${o.name}`, (stop, on) => this.link.use<Large>('pc', this.place(o), { do: 'size' }, { stop, on: (p) => on(p.done, p.total) })));
    this.counting.set(false);
    if (l && this.one() === o) this.large.set(l);
  }
}
