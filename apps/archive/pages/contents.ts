import { Component, ElementRef, computed, effect, inject, input, resource, signal, untracked, viewChild } from '@angular/core';
import { TYPES, count, day, ending, kindOf, plural, size, sum } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { CopyGoing } from '../../../packages/common/pc/copy-going';
import { Icon } from '../../../packages/common/ui/icon';
import { iconOf } from '../../../packages/common/ui/icon-of';
import { NoteText, sameText, textOf } from '../../../packages/common/notes/notes';
import { Col, List, Order } from '../../../packages/common/ui/list';
import { Path, Seg } from '../../../packages/common/ui/parts';
import { aboveOf } from '../../../packages/common/wire/link';
import { besideOf } from '../../../packages/common/pc/drives';
import type { ArchiveUse } from '../archive';
import type { Item } from '../model';

/** A picture out of the archive, small. It is unpacked when it comes into sight. */
@Component({
  selector: 'a-tile',
  imports: [Icon],
  template: `
    @if (url.value(); as x) {
      <img [src]="x" alt="" loading="lazy" />
    } @else {
      <v-icon [name]="icon()" />
    }
  `,
})
export class Tile {
  readonly u = input.required<ArchiveUse>();
  readonly item = input.required<Item>();
  protected readonly icon = computed(() => (this.item().folder ? 'folder' : iconOf(this.item().name)));
  private readonly seen = signal(false);
  private last = '';
  protected readonly url = resource({
    params: () => (this.seen() && !this.item().folder && TYPES[ending(this.item().name)] && this.item().size < 20e6 && !this.u().archive()!.boxed() ? this.item() : undefined),
    loader: async ({ params: i, abortSignal }) => {
      const a = this.u().archive()!;
      const b = await a.link.useBytes('archive', a.place, { do: 'read', name: i.path }, { stop: abortSignal });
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
  selector: 'a-contents',
  imports: [Path, Seg, List, Tile, CopyGoing],
  template: `
    @if (u().archive(); as a) {
      @if (a.boxed()) {
        <div [style]="'padding: 16px 24px 0'"><div class="note plain"><b>This archive came from outside, so it is opened in a closed room.</b><span>What unpacks it can reach no other file and no network. Nothing in it can start by itself.</span></div></div>
      }
      <div class="view-head">
        <v-path [of]="path()" (went)="up($event)" />
        <div class="line">
          @if (other()) {
            <button type="button" class="link" (click)="always()">Always show this folder so</button>
          }
          @if (u().tiles()) {
            <span class="mut">Size</span>
            <v-seg name="Size of the pictures" [of]="[[false, 'small'], [true, 'large']]" [width]="64" [(value)]="large" />
          }
          <v-seg name="List or pictures" [of]="[[false, 'List', 'rowsv'], [true, 'Pictures', 'tiles']]" [value]="u().tiles()" (valueChange)="u().look1($event)" />
        </div>
      </div>
      <div class="view-main">
        @if (a.cut()) {
          <div class="note" [style]="'flex: none; margin-bottom: 12px'"><b>Only the first {{ count(a.entries().length) }} names are listed.</b><span>All others are found with "Search".</span></div>
        }
        @if (u().tiles()) {
          <div class="tiles" [class.large]="large()" [style]="'overflow: auto'" role="listbox" aria-label="Files">
            @for (i of items(); track i.path) {
              <button type="button" class="tile" role="option" [attr.aria-selected]="chosen().has(i)" (click)="chosen.set(one(i))" (dblclick)="u().show(i)" (keydown.enter)="u().show(i)" (contextmenu)="menu($event, i)">
                <span class="shot"><a-tile [u]="u()" [item]="i" /></span><span class="half cut">{{ i.name }}</span><span class="small">{{ i.folder ? files(i.files) : size(i.size) }}</span>
              </button>
            }
          </div>
        } @else {
          <v-list [name]="u().folder() || a.name" [rows]="items()" [cols]="cols()" [start]="order()" [icon]="icon" [iconLook]="look" [many]="true" [(chosen)]="chosen" none="This folder is empty." [style]="'flex: 1'" (opened)="u().show($event)" (looked)="shell.right.set(true)" (menu)="menu($event.event, $event.row)" (keyed)="key($event)" />
          <p class="small" [style]="'padding-top: 10px'">{{ chosen().size ? 'Space shows the file, Enter opens it large. Shift and arrows choose several.' : 'Enter opens, Backspace goes up. Nothing is unpacked before you open a file, and then only what it needs.' }}</p>
        }
        @if (beside().size) {
          <p class="small" [style]="'padding-top: 10px'">Versions of files lie here, too. <button type="button" class="link" (click)="every.set(!every())">{{ every() ? 'Hide them' : 'Show them' }}</button></p>
        }
      </div>
      <v-copy-going [style]="'display: block; flex: none; padding: 0 24px'" />
      <div class="foot">
        <span class="said">{{ foot() }}</span>
        @if (a.boxed()) {
          <button type="button" class="btn" (click)="u().trust()">I trust the sender ..</button>
        }
        @if (chosen().size) {
          <button type="button" class="btn" (click)="u().unpack(picked())">Unpack ..</button>
          <button type="button" class="btn main" [disabled]="chosen().size !== 1" (click)="u().show(picked()[0]!)">Open</button>
        }
      </div>
    }
  `,
})
export class Contents {
  protected readonly shell = inject(Shell);
  readonly u = input.required<ArchiveUse>();
  protected readonly large = signal(false);
  protected readonly chosen = signal<ReadonlySet<Item>>(new Set());
  protected readonly picked = computed(() => [...this.chosen()]);
  private readonly lies = computed(() => this.u().archive()?.folders().get(this.u().folder()) ?? []);
  /** What lies there only because Vcol keeps versions beside a file: not listed, as on drives. */
  protected readonly beside = computed(() => besideOf(this.lies().map((i) => i.name)));
  protected readonly every = signal(false);
  protected readonly items = computed(() => (this.every() || !this.beside().size ? this.lies() : this.lies().filter((i) => !this.beside().has(i.name))));
  protected readonly path = computed(() => [this.u().archive()?.name ?? '', ...(this.u().folder() ? this.u().folder().split('/') : [])]);
  protected readonly count = count;
  protected readonly size = size;
  protected readonly files = (n: number): string => plural(n, 'file');
  protected readonly one = (i: Item): ReadonlySet<Item> => new Set([i]);
  protected readonly icon = (i: Item) => (i.folder ? ('folder' as const) : iconOf(i.name));
  /** Programs are marked in an archive of somebody else. */
  protected readonly look = (i: Item): string => (this.u().archive()?.boxed() && this.programs(i) ? 'amb' : '');
  private programs(i: Item): number {
    if (!i.folder) return kindOf(i.name) === 'program' || (i.entry?.mode ?? 0) & 0o111 ? 1 : 0;
    return (this.u().archive()?.entries() ?? []).filter((e) => e.path.startsWith(`${i.path}/`) && e.kind !== 'folder' && kindOf(e.path) === 'program').length;
  }
  private title(i: Item): string {
    return textOf(this.u().notes()?.find('entry', i.path), 'title');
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
    return this.u().changes() && !!this.u().notes()?.ready() && !sameText(this.shown(), { ...(was?.['as'] === 'pictures' ? { as: 'pictures' } : {}), ...(this.order() ? { sort: this.order()! } : {}) });
  });
  protected always(): void {
    const folder = this.u().folder();
    const now = this.shown();
    void this.u().notes()!.told(() => this.u().notes()!.save('view', folder || '/', Object.keys(now).length ? { below: folder, ...now } : null, this.u().viewOf(folder)), 'It is always shown so');
  }
  protected readonly cols = computed<readonly Col<Item>[]>(() => [
    { title: 'Name', grow: 3, text: (i) => i.name, order: (a, b) => Number(b.folder) - Number(a.folder) || a.name.localeCompare(b.name, 'en', { numeric: true }) },
    ...(this.items().some((i) => this.title(i)) ? [{ title: 'Title', grow: 3, text: (i: Item) => this.title(i), order: (a: Item, b: Item) => this.title(a).localeCompare(this.title(b), 'en', { numeric: true }) }] : []),
    { title: this.items().some((i) => i.folder) ? 'Files' : '', width: 100, right: true, look: 'num', text: (i) => (i.folder ? count(i.files) : ''), order: (a, b) => a.files - b.files },
    { title: 'Size', width: 130, right: true, look: 'num', text: (i) => size(i.size), order: (a, b) => a.size - b.size },
    this.u().archive()?.boxed()
      ? { title: 'To know', grow: 2, look: 'mut', text: (i) => (i.folder ? (this.programs(i) ? `${this.programs(i)} of them are programs` : '') : this.programs(i) ? 'a program' : '') }
      : { title: 'Changed', width: 190, look: 'mut', text: (i) => day(i.mtime), order: (a, b) => a.mtime - b.mtime },
  ]);
  protected readonly foot = computed(() => {
    const all = this.items();
    const c = this.picked();
    if (c.length) return `${count(c.length)} of ${count(all.length)} chosen, ${size(sum(c.map((i) => i.size)))}`;
    const f = all.filter((i) => i.folder).length;
    return `${plural(f, 'folder')}, ${plural(all.length - f, 'file')}`;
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
      if (c.length === 1) u.status.set((this.told = `${c[0]!.name}, ${size(c[0]!.size)}`));
      else if (this.told && untracked(u.status) === this.told) u.status.set(`${plural(u.archive()!.total().files, 'file')} packed in ${size(u.archive()!.info()!.size)}`);
    });
  }
  protected up(k: number): void {
    this.u().go(this.u().folder().split('/').slice(0, k).join('/'));
  }
  protected menu(e: MouseEvent, i: Item): void {
    if (!this.chosen().has(i)) this.chosen.set(new Set([i]));
    this.shell.menu(e, this.u().menuOf(this.picked()));
  }
  protected key(e: KeyboardEvent): void {
    const c = this.picked();
    const u = this.u();
    if (e.key === 'Backspace' && u.folder()) u.go(aboveOf(u.folder()));
    else if (e.key === 'Delete' && c.length && u.changes()) void u.takeOut(c);
    else if (e.key === 'F2' && c.length === 1 && u.changes()) void u.rename(c[0]!);
    else return;
    e.preventDefault();
  }
}
