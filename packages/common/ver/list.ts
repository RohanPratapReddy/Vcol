import { Component, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { count, day, moment, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { wordsOf } from '../notes/notes';
import { Icon } from '../ui/icon';
import { Col, List as Rows } from '../ui/list';
import { Kv } from '../ui/parts';
import { Brief, FileChange, Version, did } from './family';
import { Going } from './going';
import type { VersionsPlace } from './place';

const grown = (now: number, was: number | undefined): string => (was === undefined ? '' : now === was ? 'the same size' : now > was ? `+${size(now - was)}` : `−${size(was - now)}`);

/** All versions of one file; the first page of them. */
@Component({
  selector: 'v-ver-list',
  imports: [Going, Rows, Icon, Kv],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    @if (f.has() === null) {
      <p class="wait">Looking for its versions ..</p>
    } @else if (f.lost()) {
      <div class="body">
        <div class="head"><h1>The list of versions is missing</h1><span class="mut">but the versions are all there</span></div>
        <div class="note"><b>The file with the names and dates of the versions was not found.</b><span>Perhaps {{ f.name }} was moved without the files that belong to it. Look there first.</span></div>
        <h2 class="gap">Can it be made again? Yes, from the versions themselves:</h2>
        @for (l of again; track l[0]) {
          <div class="line"><v-icon [name]="l[1] ? 'tick' : 'cross'" [class]="l[1] ? 'grn' : 'amb'" /><span>{{ l[0] }}</span></div>
        }
      </div>
      <div class="foot"><span class="said">The versions are only read</span><button type="button" class="btn main" [disabled]="busy()" (click)="rebuild()">Make it again</button></div>
    } @else if (f.was()) {
      <div class="center">
        <span class="ring"><v-icon name="keepit" /></span>
        <h1>Was {{ f.name }} called {{ f.was() }} before?</h1>
        <p>{{ f.was() }} is not there any more, but its versions are,
and the newest of them has the same content.</p>
        <div class="line gap"><button type="button" class="btn" [disabled]="busy()" (click)="f.was.set('')">No, begin anew</button><button type="button" class="btn main" [disabled]="busy()" (click)="follow()">Yes, take its versions along</button></div>
      </div>
    } @else if (!f.has()) {
      <div class="center">
        <span class="ring"><v-icon name="keepit" /></span>
        <h1>{{ f.name }} has no {{ f.word }}s yet</h1>
        <p>{{ good() }}</p>
        @if (f.strays().length) {
          <div class="wide note" [style]="'margin: 0 0 20px; text-align: left'"><b>Did it have another name before?</b><span>{{ f.strays().length === 1 ? 'This file is' : 'These files are' }} not in the folder any more, but {{ f.strays().length === 1 ? 'its' : 'their' }} versions are. Take them along only when it is the same file.</span>
            @for (w of f.strays().slice(0, 5); track w) {
              <div class="line gap"><span class="cut" [style]="'flex: 1'" [title]="w">{{ w }}</span><button type="button" class="btn" [disabled]="busy()" (click)="follow(w)">Yes, this one</button></div>
            }
          </div>
        }
        <div class="wide" [style]="'margin-top: 0'">
          <label><b>Name of the first {{ f.word }}</b><input #n class="field gap" [style]="'width: 100%'" value="Begin" (keydown.enter)="begin(n.value)" /></label>
          <h2 [style]="'margin: 28px 0 10px'">What it needs</h2>
          <v-kv [wide]="true" [of]="needs()" />
        </div>
        <div class="line gap"><button type="button" class="btn main" [disabled]="busy()" (click)="begin(n.value)">Begin</button></div>
        <div class="wide" [style]="'margin-top: 0'"><v-ver-going [f]="f" /></div>
        <p class="small gap">{{ f.name }} itself stays as it is, for every program.</p>
      </div>
    } @else {
      <div class="view-main" [style]="'padding-top: 14px'">
        <div class="head"><h1>{{ f.name }}</h1><span class="mut">{{ about() }}</span></div>
        @if (bars().length > 1) {
          <p class="mut">Rows in each version</p>
          <div [style]="'display: flex; flex: none; align-items: flex-end; gap: 12px; height: 104px; margin-bottom: 14px; border-bottom: 1px solid var(--field)'" role="img" [attr.aria-label]="'Rows in each version: ' + barsSaid()">
            @for (b of bars(); track b.v.version) {
              <button type="button" [style]="'flex: 1; max-width: 85px; text-align: center'" [title]="name(b.v) + ': ' + count(b.v.rows)" (click)="chosen.set(one(b.v))">
                <span class="half" [style]="'font-size: 12px'">{{ count(b.v.rows) }}</span>
                <span [style]="'display: block; width: 48px; margin: 3px auto 0; border-radius: 3px 3px 0 0'" [style.height.px]="b.h" [style.background]="!picked() || picked() === b.v ? 'var(--s1)' : 'var(--field)'"></span>
              </button>
            }
          </div>
        }
        @if (f.word1(); as w) {
          <div class="line" [style]="'flex: none; margin-bottom: 10px'"><span>Only with the keyword <b>{{ w }}</b></span><button type="button" class="link" (click)="f.word1.set('')">Show all</button></div>
        }
        <v-list [style]="'flex: 1'" [name]="f.name" [height]="42" [rows]="rows()" [cols]="cols()" [icon]="icon" [(chosen)]="chosen" (opened)="f.one ? f.openOld($event) : f.whatChanged($event)" (looked)="f.openOld($event)" (menu)="menu($event.event, $event.row)" (keyed)="key($event)" />
        @if (f.sort === 'archive') {
          <p class="small" [style]="'padding: 12px 0'">A file that is the same in several packings is kept once: all {{ f.count() }} take {{ size(f.room()) }}, as single files {{ size(full()) }}.</p>
        } @else if (f.sort === 'fs') {
          <div class="note plain" [style]="'flex: none; margin: 14px 0'"><b>A single file has its own older states, too</b><span>They are made by themselves whenever a file is saved, without a state of the whole file system.</span></div>
        } @else if (f.one) {
          <p class="small" [style]="'padding: 12px 0'">Each version is the whole file as it was. What two versions have in common is kept once.</p>
        } @else if (f.sort === 'database') {
          <p class="small" [style]="'padding: 12px 0'">Structure: tables, columns, rules and links.</p>
        }
      </div>
      <div class="foot">
        <span class="said">{{ picked() ? '1 ' + f.word + ' chosen' : 'A lock: kept for good' }}</span>
        @if (picked(); as v) {
          <button type="button" class="btn" (click)="f.openOld(v)">{{ f.files && !f.one ? 'Look into it' : 'Open it' }}</button>
          @if (f.gone() || f.broken()) {
            <button type="button" class="btn main" (click)="f.bring(v)">Go back to this {{ f.word }} ..</button>
          } @else if (f.one) {
            <button type="button" class="btn" (click)="f.compareWith(v.version)">Compare with now</button>
            <button type="button" class="btn main" (click)="f.bring(v)">Go back to this version ..</button>
          } @else if (f.sort === 'archive') {
            <button type="button" class="btn" (click)="f.export(v)">Save as a file ..</button>
            <button type="button" class="btn main" [disabled]="v.parent === null" (click)="f.whatChanged(v)">What changed</button>
          } @else {
            <button type="button" class="btn" (click)="f.back(v.version)">{{ f.sort === 'fs' ? 'A folder from it ..' : f.sort === 'database' ? 'A table from it ..' : 'Get rows from it ..' }}</button>
            @if (f.sort === 'dataset') {
              <button type="button" class="btn main" (click)="f.compareWith(v.version)">Compare with now</button>
            } @else {
              <button type="button" class="btn main" [disabled]="v.parent === null" (click)="f.whatChanged(v)">What changed</button>
            }
          }
        } @else {
          @if (f.gone() || f.broken()) {
            <button type="button" class="btn main" [disabled]="!f.newest()" (click)="f.bring(f.newest()!)">Go back to the newest version ..</button>
          } @else {
          <button type="button" class="btn" [disabled]="!f.newest()" (click)="f.compareWith(f.newest()!.version)">Compare ..</button>
          <button type="button" class="btn main" (click)="f.keepNow()">Keep now ..</button>
          }
        }
      </div>
    }
  `,
})
export class List {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly rows = computed(() => {
    const w = this.f().word1();
    return w ? this.f().list().filter((v) => wordsOf(this.f().notes?.find('version', String(v.version))).includes(w)) : this.f().list();
  });
  protected readonly busy = signal(false);
  protected readonly chosen = signal<ReadonlySet<Version>>(new Set());
  protected readonly picked = computed(() => [...this.chosen()][0] ?? null);
  private readonly files = signal<ReadonlyMap<number, { readonly n: number; readonly all: readonly FileChange[] }>>(new Map());
  protected readonly count = count;
  protected readonly size = size;
  protected readonly again = [['all versions with names, notes and dates', true], ['which data belongs to which version', true], ['the trial copies', true], ['which versions are kept for good: mark them again', false]] as const;
  protected readonly icon = (v: Version) => (v.keep ? ('lock' as const) : this.f().sort === 'archive' ? ('box' as const) : ('keepit' as const));
  protected readonly name = (v: Version): string => this.f().called(v.version);
  protected readonly one = (v: Version): ReadonlySet<Version> => new Set([v]);
  protected readonly full = computed(() => this.f().list().reduce((a, v) => a + v.bytes, 0));
  protected readonly about = computed(() => {
    const f = this.f();
    const l = f.list();
    const t = f.sort === 'database' ? ` with ${plural(f.newest()?.tables ?? 0, 'table')}` : '';
    return `${f.kind}${t}, ${plural(l.length, f.word)}${l.length > 1 ? ` since ${day(l.at(-1)!.time)}` : ''}`;
  });
  protected readonly good = computed(() => ({ dataset: 'It is a dataset. With versions you can count again with the numbers of last month,\nand see what changed since.', database: 'It is a database. With versions you can bring a table back that somebody emptied,\nand see when a column came in.', archive: 'It is an archive. With packings you can get a file as it was,\nand prove what was in it at the end of the year.', fs: 'It is a file system. With versions you can keep all its folders as they are at\none moment, see what changed, and bring a folder back.', file: 'Keep it as it is now, and go on working in it with any program.\nLater you can see what changed, and go back.' })[this.f().sort]);
  private readonly bytes = signal(0);
  private readonly where = signal('');
  protected readonly needs = computed(() => [['Now', `${size(this.bytes())}, one full copy`], ['Later', 'only what changes'], ['Place', this.where() || `beside it, in ${this.f().name.replace(/\.vcol$/, '')}.versions`]] as const);
  protected readonly bars = computed(() => {
    if (this.f().sort !== 'dataset') return [];
    const l = this.f().list().slice(0, 12).reverse();
    const top = Math.max(1, ...l.map((v) => v.rows));
    return l.map((v) => ({ v, h: Math.max(2, Math.round((66 * v.rows) / top)) }));
  });
  protected readonly barsSaid = computed(() => this.bars().map((b) => `${this.name(b.v)} ${b.v.rows}`).join(', '));
  protected readonly cols = computed<readonly Col<Version>[]>(() => {
    const f = this.f();
    const n = (get: (v: Version) => number, sign = '') => (v: Version): string => (get(v) ? sign + count(get(v)) : '');
    const files = (what: FileChange['what']) => (v: Version): string => {
      const c = this.files().get(v.version)?.all.filter((x) => x.what === what).length;
      return c ? count(c) : '';
    };
    const num = { width: 88, right: true, look: 'num' } as const;
    const base: Col<Version>[] = [
      { title: { archive: 'Packing', fs: 'State', dataset: 'Version', database: 'Version', file: 'Version' }[f.sort], grow: 1, text: this.name, order: (a, b) => this.name(a).localeCompare(this.name(b)) },
      { title: 'Kept on', width: 150, firm: true, look: 'mut', text: (v) => moment(v.time), order: (a, b) => a.time - b.time },
    ];
    const by: Col<Version> = { spare: 9, title: 'By', width: 80, look: 'mut', text: (v) => v.author };
    if (f.one) return [...base, by, { ...num, width: 110, title: 'Size', text: (v) => size(v.bytes), order: (a, b) => a.bytes - b.bytes }, { ...num, width: 150, spare: 4, title: 'Than before', text: (v) => grown(v.bytes, f.find(v.parent ?? 0)?.bytes) }];
    if (f.sort === 'dataset') return [...base, by, { ...num, title: 'Rows', text: (v) => count(v.rows) }, { ...num, spare: 4, title: 'New', text: n((v) => did(v.changes).in, '+') }, { ...num, spare: 5, title: 'Changed', text: n((v) => did(v.changes).cells) }, { ...num, spare: 3, title: 'Gone', text: n((v) => did(v.changes).out, '-') }];
    if (f.sort === 'database') return [...base, by, { ...num, spare: 6, title: 'Tables', text: n((v) => v.changes.length) }, { ...num, spare: 4, title: 'New rows', text: n((v) => did(v.changes).in) }, { ...num, spare: 5, title: 'Changed', text: n((v) => did(v.changes).cells) }, { ...num, spare: 3, title: 'Gone', text: n((v) => did(v.changes).out) }, { title: 'Structure', width: 160, text: (v) => did(v.changes).shape }];
    const c = [{ ...num, spare: 6, title: 'Files', text: (v: Version) => (this.files().has(v.version) ? count(this.files().get(v.version)!.n) : '..') }, { ...num, spare: 4, title: 'New', text: files('new') }, { ...num, spare: 5, title: f.sort === 'fs' ? 'Changed' : 'Replaced', text: files('changed') }, { ...num, title: f.sort === 'fs' ? 'Deleted' : 'Taken out', text: files('gone') }];
    return [...base, ...c, f.sort === 'fs' ? { ...num, spare: 5, title: 'Rights', text: files('rights') } : { ...num, width: 110, spare: 7, title: 'As one file', text: (v) => size(v.bytes) }];
  });

  constructor() {
    effect(() => {
      const v = this.picked();
      untracked(() => this.f().chosen.set(v));
    });
    // versions made anew are other objects
    effect(() => {
      const l = this.f().list();
      untracked(() => {
        const p = this.picked();
        if (p && !l.includes(p)) this.chosen.set(new Set(l.filter((v) => v.version === p.version)));
        if (this.f().files && !this.f().one) void this.look(l);
      });
    });
    effect(() => {
      const f = this.f();
      if (f.has() !== null) f.use.status.set(f.standing());
      if (f.has() === false) untracked(() => void f.link.use<{ size: number }>('file', f.place, { do: 'facts' }).then((x) => this.bytes.set(x.size), () => undefined).then(() => f.ask<Brief>({ do: 'brief' })).then((b) => b.where && this.where.set(`beside it, in ${b.where}`), () => undefined));
    });
  }
  /** Counts the files, one version after the other, so that the page is there at once. */
  private async look(l: readonly Version[]): Promise<void> {
    const f = this.f();
    for (const v of l.slice(0, 40)) {
      if (this.files().has(v.version)) continue;
      const now = await f.names(v.version).catch(() => null);
      if (!now || f.list() !== l) return;
      const all = v.parent === null || !f.find(v.parent) ? now.filter((x) => x.kind !== 'folder').map((x): FileChange => ({ path: x.path, what: 'new', was: null, now: x })) : await f.between(v.parent, v.version).catch(() => []);
      this.files.update((m) => new Map(m).set(v.version, { n: now.filter((x) => x.kind !== 'folder').length, all }));
    }
  }
  protected async begin(name: string): Promise<void> {
    this.busy.set(true);
    await this.f().begin(name.trim() || 'Begin');
    this.busy.set(false);
  }
  protected async follow(was?: string): Promise<void> {
    this.busy.set(true);
    await this.f().follow(was);
    this.busy.set(false);
  }
  protected async rebuild(): Promise<void> {
    this.busy.set(true);
    const r = await this.shell.try(() => this.f().ask<{ versions: number }>({ do: 'rebuild' }));
    this.busy.set(false);
    if (!r) return;
    await this.f().again();
    this.shell.say(`${plural(r.versions, this.f().word)} found again. Mark again what is kept for good`);
  }
  protected menu(e: MouseEvent, v: Version): void {
    this.shell.menu(e, this.f().menuOf(v));
  }
  protected key(e: KeyboardEvent): void {
    const v = this.picked();
    if (!v) return;
    if (e.key === 'F2') void this.f().rename(v);
    else if ((e.ctrlKey || e.metaKey) && e.key === 'c') this.f().copyName(v);
    else return;
    e.preventDefault();
  }
}
