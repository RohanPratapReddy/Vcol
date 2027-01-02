import { Component, ElementRef, computed, effect, inject, input, resource, signal, untracked, viewChild } from '@angular/core';
import { TYPES, count, day, ending, kindOf, moment, plural, size, sum } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { CopyGoing } from '../../../packages/common/pc/copy-going';
import { NoteText, sameText, textOf } from '../../../packages/common/notes/notes';
import { NotePart } from '../../../packages/common/notes/part';
import { askText } from '../../../packages/common/ui/ask';
import { Icon } from '../../../packages/common/ui/icon';
import { iconOf } from '../../../packages/common/ui/icon-of';
import { Col, List, Order } from '../../../packages/common/ui/list';
import { Kv, Path, Seg } from '../../../packages/common/ui/parts';
import { aboveOf } from '../../../packages/common/wire/link';
import { besideOf } from '../../../packages/common/pc/drives';
import type { ExplorerUse } from '../explorer';
import { Item, may, whoMay } from '../model';

const WHY = 'There is none. Switch to "Change" to add one.';
const MODES = { linux: 'like Linux', mask8: '8 for each', mask16: 'all 16 for each' } as const;
@Component({
  selector: 'x-tile',
  imports: [Icon],
  template: `
    @if (url.value(); as x) {
      <img [src]="x" alt="" />
    } @else {
      <v-icon [name]="icon()" />
    }
  `,
})
export class FileTile {
  readonly u = input.required<ExplorerUse>();
  readonly item = input.required<Item>();
  protected readonly icon = computed(() => (this.item().kind === 'folder' ? 'folder' : iconOf(this.item().name)));
  private readonly seen = signal(false);
  private last = '';
  protected readonly url = resource({
    params: () => (this.seen() && this.item().kind === 'file' && TYPES[ending(this.item().name)] && this.item().size < 20e6 && may(this.item(), 'read') ? this.item() : undefined),
    loader: async ({ params: i, abortSignal }) => {
      const fs = this.u().fs()!;
      const b = await fs.link.useBytes('fs', fs.place, { do: 'read', path: i.path }, { stop: abortSignal });
      URL.revokeObjectURL(this.last);
      return (this.last = URL.createObjectURL(new Blob([b], { type: TYPES[ending(i.name)] })));
    },
  });
  constructor() {
    const see = new IntersectionObserver((all) => all.some((x) => x.isIntersecting) && this.seen.set(true), { rootMargin: '300px' });
    see.observe(inject<ElementRef<HTMLElement>>(ElementRef).nativeElement);
    effect((clean) => clean(() => (see.disconnect(), URL.revokeObjectURL(this.last))));
  }
}

@Component({
  selector: 'x-files',
  imports: [Path, Seg, List, FileTile, Icon, CopyGoing],
  template: `
    @if (u().fs(); as fs) {
      <div class="view-head">
        <v-path [of]="path()" (went)="up($event)" />
        <div class="line">
          @if (other()) {
            <button type="button" class="link" (click)="always()">Always show this folder so</button>
          }
        <v-seg name="List or pictures" [of]="[[false, 'List', 'rowsv'], [true, 'Pictures', 'tiles']]" [value]="u().tiles()" (valueChange)="u().look1($event)" />
        </div>
      </div>
      @if (closed(); as why) {
        <div class="center">
          <span class="ring"><v-icon name="lock" /></span>
          <h1>You may not look into this folder</h1>
          <p>{{ why }}</p>
          <div class="line"><button type="button" class="btn" (click)="u().why(u().folder())">Why?</button><button type="button" class="btn" (click)="u().somebodyElse()">Another user ..</button></div>
          @if (owner()) {
            <p>{{ owner() }} owns this folder and can let you in.</p>
          }
        </div>
      } @else {
        <div class="view-main">
          @if (u().tiles()) {
            <div class="tiles" [style]="'overflow: auto'" role="listbox" aria-label="Files">
              @for (i of items(); track i.path) {
                <button type="button" class="tile" role="option" [attr.aria-selected]="chosen().has(i)" (click)="chosen.set(one(i))" (dblclick)="u().show(i)" (keydown.enter)="u().show(i)" (contextmenu)="menu($event, i)">
                  <span class="shot"><x-tile [u]="u()" [item]="i" /></span><span class="half cut">{{ i.name }}</span><span class="small">{{ i.kind === 'folder' ? 'folder' : size(i.size) }}, {{ fs.called(i.owner) }}</span>
                </button>
              }
            </div>
          } @else {
            <v-list [style]="'flex: 1'" [name]="u().folder()" [rows]="items()" [cols]="cols()" [start]="order()" [icon]="icon" [many]="true" [(chosen)]="chosen" [none]="read() ? 'This folder is empty.' : 'Reading ..'" (opened)="u().show($event)" (looked)="shell.right.set(true)" (menu)="menu($event.event, $event.row)" (keyed)="key($event)" />
            @if (u().folder() === '/') {
              <p class="small" [style]="'padding-top: 10px'">Everything is in one file. You see it as the user {{ fs.user() }}.</p>
            }
          }
          @if (beside().size) {
            <p class="small" [style]="'padding-top: 10px'">Versions of files lie here, too. <button type="button" class="link" (click)="every.set(!every())">{{ every() ? 'Hide them' : 'Show them' }}</button></p>
          }
        </div>
      <v-copy-going [style]="'display: block; flex: none; padding: 0 24px'" />
        <div class="foot"><span class="said">{{ foot() }}</span>
          @if (picked().length) {
            <button type="button" class="btn" (click)="u().saveOut(picked())">Save outside ..</button><button type="button" class="btn main" [disabled]="picked().length !== 1" (click)="u().show(picked()[0]!)">Open</button>
          }
        </div>
      }
    }
  `,
})
export class Files {
  protected readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly chosen = signal<ReadonlySet<Item>>(new Set());
  protected readonly picked = computed(() => [...this.chosen()]);
  protected readonly read = computed(() => this.u().fs()?.folders().has(this.u().folder()) ?? false);
  private readonly lies = computed(() => this.u().fs()?.folders().get(this.u().folder()) ?? []);
  /** What lies there only because Vcol keeps versions beside a file: not listed, as on drives. */
  protected readonly beside = computed(() => besideOf(this.lies().map((i) => i.name)));
  protected readonly every = signal(false);
  protected readonly items = computed(() => (this.every() || !this.beside().size ? this.lies() : this.lies().filter((i) => !this.beside().has(i.name))));
  protected readonly closed = computed(() => this.u().fs()?.closed().get(this.u().folder()) ?? '');
  protected readonly owner = computed(() => this.u().fs()?.called(this.u().fs()?.item(this.u().folder())?.owner ?? 0) ?? '');
  protected readonly path = computed(() => [this.u().fs()?.name ?? '', ...this.u().folder().split('/').filter(Boolean)]);
  protected readonly size = size;
  protected readonly one = (i: Item): ReadonlySet<Item> => new Set([i]);
  protected readonly icon = (i: Item) => (i.kind === 'folder' ? ('folder' as const) : i.kind === 'link' ? ('link' as const) : !may(i, 'read') ? ('lock' as const) : iconOf(i.name));
  private title(i: Item): string {
    return textOf(this.u().notes()?.find('path', String(i.id)), 'title');
  }
  private readonly table = viewChild<List<Item>>(List);
  protected readonly order = computed<Order | null>(() => {
    const s = this.u().viewOf(this.u().folder())?.text['sort'] as Partial<Order> | undefined;
    return typeof s?.by === 'string' ? { by: s.by, up: s.up !== false } : null;
  }, { equal: (a, b) => a?.by === b?.by && a?.up === b?.up });
  private readonly shown = computed<NoteText>(() => {
    const sort = this.u().tiles() ? this.order() : (this.table()?.sort() ?? null);
    return { ...(this.u().tiles() ? { as: 'pictures' } : {}), ...(sort ? { sort } : {}) };
  });
  /** It is shown in another way than the one that was kept for it. */
  protected readonly other = computed(() => {
    const was = this.u().viewOf(this.u().folder())?.text;
    return this.u().says() && !!this.u().notes()?.ready() && !sameText(this.shown(), { ...(was?.['as'] === 'pictures' ? { as: 'pictures' } : {}), ...(this.order() ? { sort: this.order()! } : {}) });
  });
  protected always(): void {
    const folder = this.u().folder();
    const now = this.shown();
    void this.u().notes()!.told(() => this.u().notes()!.save('view', folder, Object.keys(now).length ? now : null, this.u().viewOf(folder)), 'It is always shown so');
  }
  protected readonly cols = computed<readonly Col<Item>[]>(() => {
    const fs = this.u().fs();
    const called = (n: number): string => fs?.called(n) ?? '';
    return [
      { title: 'Name', grow: 3, text: (i) => i.name, order: (a, b) => a.name.localeCompare(b.name, 'en', { numeric: true }) },
      ...(this.items().some((i) => this.title(i)) ? [{ title: 'Title', grow: 3, text: (i: Item) => this.title(i), order: (a: Item, b: Item) => this.title(a).localeCompare(this.title(b), 'en', { numeric: true }) }] : []),
      { title: 'Owner', width: 110, look: 'mut', text: (i) => called(i.owner), order: (a, b) => called(a.owner).localeCompare(called(b.owner)) },
      { title: 'Group', width: 100, look: 'mut', text: (i) => called(i.group) },
      { title: 'Who may', width: 130, look: 'mut', text: whoMay },
      { title: this.u().folder() === '/' && this.items().every((i) => i.kind === 'folder') ? 'Files' : 'Size', width: 100, right: true, look: 'num', text: (i) => (i.kind === 'folder' ? (i.files === undefined ? '' : count(i.files)) : size(i.size)), order: (a, b) => a.size - b.size },
      { title: 'Changed', width: 120, look: 'mut', text: (i) => day(i.mtime_ms), order: (a, b) => a.mtime_ms - b.mtime_ms },
    ];
  });
  protected readonly foot = computed(() => {
    const c = this.picked();
    const all = this.items();
    if (c.length) return `${c.length} of ${count(all.length)} chosen, ${size(sum(c.map((i) => i.size)))}`;
    const f = all.filter((i) => i.kind === 'folder').length;
    return [f ? plural(f, 'folder') : '', all.length - f ? plural(all.length - f, 'file') : ''].filter(Boolean).join(', ');
  });
  /** What it said about the chosen one, so that it goes with it. */
  private told = '';
  constructor() {
    effect(() => {
      this.items();
      untracked(() => this.chosen.set(new Set()));
    });
    effect(() => {
      const c = this.picked();
      const u = this.u();
      u.picked.set(c);
      if (c.length === 1) u.status.set((this.told = c[0]!.kind === 'folder' ? c[0]!.name : `${c[0]!.name}, ${size(c[0]!.size)}`));
      else if (this.closed()) u.status.set(`${u.folder().slice(1)}: you may see the name, not more`);
      else if (this.told && untracked(u.status) === this.told) u.status.set(`You see what ${u.fs()?.user()} may see`);
    });
  }
  protected up(k: number): void {
    this.u().go(`/${this.u().folder().split('/').filter(Boolean).slice(0, k).join('/')}`);
  }
  protected menu(e: MouseEvent, i: Item): void {
    if (!this.chosen().has(i)) this.chosen.set(new Set([i]));
    this.shell.menu(e, this.u().menuOf(this.picked()));
  }
  protected key(e: KeyboardEvent): void {
    const c = this.picked();
    const u = this.u();
    if (e.key === 'Backspace' && u.folder() !== '/') u.go(aboveOf(u.folder()) || '/');
    else if (e.key === 'Delete' && c.length && u.changes()) void u.remove(c);
    else if (e.key === 'F2' && c.length === 1 && u.changes()) void u.rename(c[0]!);
    else return;
    e.preventDefault();
  }
}

@Component({
  selector: 'x-self-side',
  imports: [Kv, NotePart],
  template: `
    @if (u().fs()?.facts(); as f) {
      <section class="part"><h3>This file system</h3><v-kv [of]="[['Files and folders', count(f.files + f.folders)], ['In use', size(f.bytes)], ['On the disk', size(f.size)], ['Rights', modes[f.mode]]]" /></section>
      <v-note-part [notes]="u().notes()" kind="files" key="files" [called]="u().fs()!.name" [words]="false" [first]="true" [may]="u().says()" [why]="why" />
      <section class="part"><h3>You</h3><v-kv [of]="[['User', f.user.name], ['Groups', groups()]]" /><button type="button" class="link" (click)="u().somebodyElse()">Another user ..</button></section>
      <section class="part"><h3>Older states</h3><v-kv [of]="[['Kept of each file', '' + f.most], ['Take up', size(f.older)]]" /></section>
      <section class="part"><button type="button" class="btn main" (click)="u().connect()">Use as a folder ..</button><p class="small gap">Then every program can open these files.</p></section>
    }
  `,
})
export class SelfSide {
  readonly u = input.required<ExplorerUse>();
  protected readonly count = count;
  protected readonly size = size;
  protected readonly why = WHY;
  protected readonly modes = MODES;
  protected readonly groups = computed(() => this.u().fs()!.groupsOf(this.u().fs()!.facts()!.user.id).join(', ') || 'none');
}

@Component({
  selector: 'x-stat-side',
  imports: [NotePart, Kv, Icon],
  template: `
    <section class="part"><h3>{{ item().name }}</h3><v-kv [of]="facts()" /></section>
    <v-note-part [notes]="u().notes()" kind="path" [key]="'' + item().id" [called]="item().name" [more]="{ path: item().path }" [may]="u().changes() && may('write-meta')" [why]="u().changes() ? 'There is none, and you may not add one.' : why" (word)="u().searchAgain({ for: $event })" />
    <section class="part"><h3>You may</h3>
      @for (s of can(); track s[0]) {
        <div class="line" [style]="'margin: 0; min-height: 26px'"><v-icon [name]="s[1] ? 'tick' : 'cross'" [class]="s[1] ? 'grn' : ''" /><span>{{ s[0] }}</span></div>
      }
    </section>
    <section class="part"><h3>Notes of programs</h3>
      @if (notes.value(); as n) {
        <v-kv [of]="n" />
        @if (!n.length) {
          <p class="small">None.</p>
        }
      }
      @if (u().changes() && may('write-meta')) {
        <button type="button" class="link" (click)="add()">Add one</button>
      }
    </section>
  `,
})
export class StatSide {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  readonly item = input.required<Item>();
  protected readonly why = WHY;
  protected may(r: 'write-meta'): boolean {
    return may(this.item(), r);
  }
  protected readonly facts = computed<readonly (readonly [string, string])[]>(() => {
    const i = this.item();
    const k = i.kind === 'file' ? kindOf(i.name) : i.kind;
    return [['Kind', i.target ? `leads to ${i.target}` : k === 'other' ? 'file' : k], ...(i.kind === 'file' ? [['Size', size(i.size)] as const] : []), ['Changed', moment(i.mtime_ms)], ['Owner', this.u().fs()!.called(i.owner)], ...(i.names > 1 && i.kind === 'file' ? [['Names', String(i.names)] as const] : [])];
  });
  protected readonly can = computed(() => {
    const i = this.item();
    return [['read it', may(i, 'read')], ['write it', may(i, 'write')], ['rename and delete it', may(i, 'delete') && may(i, 'rename')], ['change its rights', may(i, 'write-acl')]] as const;
  });
  protected readonly notes = resource({
    params: () => ({ i: this.item(), f: this.u().fs() }),
    loader: async ({ params: p }) => (p.i.attributes ? (await p.f!.ask<readonly { name: string; text: string | null }[]>({ do: 'attrs', path: p.i.path })).map((a) => [a.name, a.text ?? '(bytes)'] as const) : []),
  });
  protected async add(): Promise<void> {
    const t = await askText(this.shell, { title: `A note at ${this.item().name}`, word: 'Name = text', value: 'user.note = ', button: 'Add it' });
    const at = t?.indexOf('=') ?? -1;
    if (!t || at < 1) return;
    await this.u().does({ do: 'attr_set', path: this.item().path, name: t.slice(0, at).trim(), text: t.slice(at + 1).trim() }, 'The note is there');
  }
}
