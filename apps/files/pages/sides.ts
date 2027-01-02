import { Component, DestroyRef, computed, effect, inject, input, output, signal, untracked, viewChild, viewChildren } from '@angular/core';
import { byName, moment, plural, size, sum } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Page } from '../../../packages/common/frame/use';
import { Computer, thingIcon } from '../../../packages/common/pc/computer';
import { Copying } from '../../../packages/common/pc/copy';
import { CopyGoing } from '../../../packages/common/pc/copy-going';
import { At, besideOf } from '../../../packages/common/pc/drives';
import { iconOf } from '../../../packages/common/ui/icon-of';
import type { IconName } from '../../../packages/common/ui/icons';
import { Col, List } from '../../../packages/common/ui/list';
import type { MenuItem } from '../../../packages/common/ui/menu';
import { Path, Pick, Seg } from '../../../packages/common/ui/parts';
import { aboveOf } from '../../../packages/common/wire/link';
import type { Archive } from '../../archive/model';
import type { ExplorerUse } from '../explorer';
import { whoMay } from '../model';

/** Where a side is: in the open file system, in an archive, or in a folder of this computer. */
export type Stand = { readonly fs: string } | { readonly arc: Archive; readonly path: string } | { readonly pc: At };
const pathIn = (a: Stand): string => ('fs' in a ? a.fs : 'arc' in a ? a.path : a.pc.path);
/** Another folder of the same place. */
const gone = (a: Stand, path: string): Stand => ('fs' in a ? { fs: path.startsWith('/') ? path : `/${path}` } : 'arc' in a ? { arc: a.arc, path } : { pc: { folder: a.pc.folder, path } });
const inVcol = (a: Stand): boolean => !('pc' in a);
/** Both sides, kept by the use: opening another file system closes its pages. */
export class Sides {
  readonly at = [signal<Stand | null>(null), signal<Stand | null>(null)] as const;
  readonly on = signal<0 | 1>(0);
  /** Rows of this page are being drawn with the mouse. */
  drawn = false;
  /** Archives that may be written since somebody said so. */
  readonly free = new Set<Archive>();
}
interface Row {
  readonly name: string;
  /** In the file system, or below the drive. */
  readonly path: string;
  readonly folder: boolean;
  readonly file: boolean;
  readonly size: number;
  readonly mtime: number;
  readonly icon: IconName;
  readonly may: string;
}
const first = (a: Row, b: Row): number => Number(b.folder) - Number(a.folder);

@Component({
  selector: 'x-one-side',
  imports: [Path, Pick, List],
  host: { class: 'sheet side', role: 'group', '[attr.aria-label]': 'word()', '(dragover)': 'over($event)', '(dragleave)': 'aimed.set(false)', '(drop)': 'drop($event)', '[class.aimed]': 'aimed()' },
  template: `
    <div class="line" [style]="'margin: 0 0 8px; gap: 10px'">
      <v-pick [name]="'Place of the ' + word()" [of]="places()" [value]="parts().length ? -4 : place()" (valueChange)="go($event)" />
      <v-path [style]="'flex: 1; min-width: 0'" [of]="ways()" (went)="up($event)" />
    </div>
    @if (problem(); as p) {
      <div class="note" role="alert"><b>This folder cannot be shown</b><span>{{ p }}</span></div>
    } @else {
      <v-list [style]="'flex: 1; min-height: 0'" [name]="word() + ', ' + ways().join(' / ')" [rows]="rows()" [cols]="cols()" [icon]="icon" [many]="true" [drags]="true" [(chosen)]="chosen" [none]="!at() ? 'Choose a place above.' : busy() ? 'Looking ..' : copying.now().length ? 'Nothing is here yet.' : 'This folder is empty.'" (opened)="enter($event)" (dragged)="dragged.emit($event)" (menu)="menu.emit($event)" (keyed)="key($event)" />
    }
    <p class="small" [style]="'margin: 8px 0'" role="status">{{ said() }}</p>
  `,
})
export class OneSide {
  private readonly shell = inject(Shell);
  private readonly pc = inject(Computer);
  protected readonly copying = inject(Copying);
  readonly u = input.required<ExplorerUse>();
  readonly word = input.required<string>();
  readonly no = input.required<0 | 1>();
  readonly dragged = output<DragEvent>();
  readonly menu = output<{ readonly event: MouseEvent; readonly row: Row }>();
  readonly dropped = output<void>();
  protected readonly aimed = signal(false);
  readonly chosen = signal<ReadonlySet<Row>>(new Set());
  protected readonly rows = signal<readonly Row[]>([]);
  protected readonly busy = signal(false);
  protected readonly problem = signal('');
  private readonly list = viewChild<List<Row>>(List);
  readonly at = computed(() => this.u().sides.at[this.no()]());
  protected readonly icon = (r: Row): IconName => r.icon;
  /** -1: the open file system; -3: the archive that was opened here. */
  private readonly arc = computed(() => {
    const a = this.at();
    return a && 'arc' in a ? a.arc : null;
  });
  private readonly spots = computed(() => [
    ...(this.at() ? [] : [[-2, 'choose ..'] as const]),
    ...(this.u().fs() ? [[-1, this.u().fs()!.name] as const] : []),
    ...(this.arc() ? [[-3, this.arc()!.name] as const] : []),
    ...this.pc.spots().filter((s) => s.state === 'here').map((s) => [s.no, s.name] as const),
  ]);
  /** Below the top the field only says where one is, so that choosing the same place again goes to its top. */
  protected readonly places = computed<readonly (readonly [number, string, boolean?])[]>(() => [...this.spots(), ...(this.parts().length ? [[-4, this.top(), true] as const] : [])]);
  private readonly top = computed(() => this.spots().find((p) => p[0] === this.place())?.[1] ?? '');
  protected readonly place = computed(() => {
    const a = this.at();
    return !a ? -2 : 'fs' in a ? -1 : 'arc' in a ? -3 : a.pc.folder;
  });
  protected readonly parts = computed(() => {
    const a = this.at();
    return (a ? pathIn(a) : '').split('/').filter(Boolean);
  });
  protected readonly ways = computed(() => (this.at() ? [this.top(), ...this.parts()] : []));
  readonly called = computed(() => this.ways().at(-1) ?? '');
  protected readonly cols = computed<readonly Col<Row>[]>(() => [
    { title: 'Name', grow: 3, text: (r) => r.name, order: (a, b) => first(a, b) || byName(a, b) },
    { title: 'Size', width: 90, right: true, look: 'num', text: (r) => (r.file ? size(r.size) : ''), order: (a, b) => first(a, b) || a.size - b.size },
    ...(this.place() === -1 ? [{ title: 'Who may', width: 110, look: 'mut', text: (r: Row) => r.may }] : []),
    { title: 'Changed', width: 140, look: 'mut', text: (r) => moment(r.mtime), order: (a, b) => a.mtime - b.mtime },
  ]);
  protected readonly said = computed(() => {
    const c = [...this.chosen()];
    return c.length ? `${c.length} of ${this.rows().length} chosen${c.some((r) => r.file) ? `, ${size(sum(c.map((r) => r.size)))}` : ''}` : this.at() ? plural(this.rows().length, 'thing') : '';
  });

  constructor() {
    effect((clean) => {
      const a = this.at();
      this.copying.done();
      const fs = this.u().fs();
      const stop = new AbortController();
      clean(() => stop.abort());
      untracked(() => void this.read(a, fs, stop.signal));
    });
  }
  private last: Stand | null = null;
  private async read(a: Stand | null, fs: ReturnType<ExplorerUse['fs']>, stop: AbortSignal): Promise<void> {
    const same = this.last === a;
    this.last = a;
    if (!same) {
      this.rows.set([]);
      this.chosen.set(new Set());
    }
    this.problem.set('');
    this.busy.set(!!a);
    const was = new Set([...this.chosen()].map((r) => r.path));
    const put = (all: readonly Row[], more = false): void => {
      if (stop.aborted) return;
      const no = besideOf(all.map((r) => r.name));
      const rows = all.filter((r) => !no.has(r.name)).sort((x, y) => first(x, y) || byName(x, y));
      this.rows.set(rows);
      this.chosen.set(new Set(rows.filter((r) => was.has(r.path))));
      this.busy.set(more);
    };
    try {
      if (!a) return;
      if ('fs' in a) {
        if (!fs) return this.u().sides.at[this.no()].set(null);
        await fs.read(a.fs);
        const no = fs.closed().get(a.fs);
        if (stop.aborted) return;
        if (no) return this.problem.set(no);
        put((fs.folders().get(a.fs) ?? []).map((i) => ({ name: i.name, path: i.path, folder: i.kind === 'folder', file: i.kind === 'file', size: i.size, mtime: i.mtime_ms, icon: i.kind === 'folder' ? 'folder' : i.kind === 'link' ? 'link' : iconOf(i.name), may: whoMay(i) })));
      } else if ('arc' in a) {
        if (same) await a.arc.load();
        put((a.arc.folders().get(a.path) ?? []).map((i) => ({ name: i.name, path: i.path, folder: i.folder, file: !i.folder, size: i.size, mtime: i.mtime, icon: i.folder ? 'folder' : iconOf(i.name), may: '' })));
      } else
        await this.pc.list(a.pc, false, stop, (all, more) => {
          put(all.map((t) => ({ name: t.name, path: t.path, folder: t.kind === 'folder', file: t.kind === 'file', size: t.size, mtime: t.mtime, icon: thingIcon(t), may: '' })), more);
        }, (to) => this.u().sides.at[this.no()].set({ pc: to }));
    } catch (e) {
      if (!stop.aborted) this.problem.set(e instanceof Error ? e.message : String(e));
    } finally {
      if (!stop.aborted) this.busy.set(false);
    }
  }
  private set(at: Stand): void {
    this.u().sides.at[this.no()].set(at);
  }
  protected go(no: number): void {
    if (no > -4 && no !== -2) this.set(no === -1 ? { fs: '/' } : no === -3 ? { arc: this.arc()!, path: '' } : { pc: { folder: no, path: '' } });
  }
  protected up(k: number): void {
    const a = this.at();
    if (!a) return;
    const p = this.parts().slice(0, k).join('/');
    this.set(gone(a, p));
  }
  enter(r: Row): void {
    const a = this.at()!;
    if (r.folder) this.set(gone(a, r.path));
    else if ('arc' in a) this.shell.say(`${r.name} is packed. Copy it to the other side, or look at it in the archive`, 'Open the archive', () => void this.pc.open(this.u(), a.arc.place));
    else if ('fs' in a) {
      const i = this.u().fs()!.folders().get(a.fs)?.find((x) => x.path === r.path);
      if (i) void this.u().show(i);
    } else void this.u().openSide(this.no(), { folder: a.pc.folder, path: r.path });
  }
  protected key(e: KeyboardEvent): void {
    if (e.key !== 'Backspace' || !this.parts().length) return;
    this.up(this.parts().length - 1);
    e.preventDefault();
  }
  protected over(e: DragEvent): void {
    if (!this.u().sides.drawn || this.u().sides.on() === this.no()) return;
    e.preventDefault();
    e.dataTransfer!.dropEffect = 'copy';
    this.aimed.set(true);
  }
  protected drop(e: DragEvent): void {
    if (!this.aimed()) return;
    e.preventDefault();
    this.aimed.set(false);
    this.dropped.emit();
  }
  focus(): void {
    this.list()?.focus();
  }
}

/** Two folders beside each other, and copying between them. */
@Component({
  selector: 'x-two-sides',
  imports: [OneSide, Seg, CopyGoing],
  host: { class: 'sheet', '[style.height.%]': '100', '(keydown)': 'key($event)', '(dragend)': 'u().sides.drawn = false' },
  template: `
    <div class="body sides-body">
      <v-seg class="sides-turn" name="Which side" [of]="[[0, 'Left side'], [1, 'Right side']]" [value]="u().sides.on()" (valueChange)="u().sides.on.set($any($event))" [width]="100" />
      <div class="sides">
        @for (n of both; track n) {
          <x-one-side [class.on]="u().sides.on() === n" [u]="u()" [no]="n" [word]="n ? 'right side' : 'left side'" (focusin)="u().sides.on.set(n)" (pointerdown)="u().sides.on.set(n)" (dragged)="draw($event, n)" (dropped)="copy()" (menu)="menu(n, $event)" />
        }
      </div>
    </div>
    <v-copy-going [style]="'display: block; flex: none; padding: 0 24px'" />
    <div class="foot">
      <span class="said">{{ why() }}</span>
      <button type="button" class="btn main" [disabled]="!!why() || !from()?.chosen()?.size" (click)="copy()">{{ u().sides.on() ? '← Copy to the left side' : 'Copy to the right side →' }}</button>
    </div>
  `,
})
export class TwoSides {
  private readonly page = inject(Page);
  private readonly shell = inject(Shell);
  private readonly copying = inject(Copying);
  readonly u = input.required<ExplorerUse>();
  protected readonly both = [0, 1] as const;
  private readonly all = viewChildren(OneSide);
  protected readonly from = computed(() => this.all()[this.u().sides.on()]);
  private readonly to = computed(() => this.all()[1 - this.u().sides.on()]);
  protected readonly why = computed(() => {
    const s = this.u().sides;
    const [a, b] = [s.at[s.on()](), s.at[1 - s.on()]!()];
    if (!a || !b) return 'Choose a place for both sides';
    if (inVcol(a) && inVcol(b)) return 'Both sides are files of Vcol: copying needs a folder of this computer on one of them';
    if ('pc' in a && 'pc' in b && a.pc.folder === b.pc.folder && a.pc.path === b.pc.path) return 'Both sides show the same folder';
    return '';
  });
  constructor() {
    effect(() => {
      if (this.shell.now() === this.page) this.u().status.set('Copying leaves the files where they are. You say first what happens to names that are there already');
    });
    inject(DestroyRef).onDestroy(() => (this.u().sides.drawn = false));
  }
  protected draw(e: DragEvent, no: 0 | 1): void {
    this.u().sides.on.set(no);
    this.u().sides.drawn = true;
    e.dataTransfer!.effectAllowed = 'copy';
    e.dataTransfer!.setData('text/plain', [...this.all()[no]!.chosen()].map((r) => r.name).join('\n'));
  }
  protected async copy(): Promise<void> {
    const [f, t] = [this.from()!, this.to()!];
    const rows = [...f.chosen()];
    if (this.why()) return this.shell.say(this.why());
    if (!rows.length) return this.shell.say('Choose what to copy first');
    await this.u().copyBetween(f.at()!, rows.map((r) => r.path), t.at()!, t.called(), rows.every((r) => r.file) ? rows.length : undefined);
  }
  protected menu(no: 0 | 1, e: { readonly event: MouseEvent; readonly row: Row }): void {
    this.u().sides.on.set(no);
    const r = e.row;
    const a = this.all()[no]!.at()!;
    const other = this.u().sides.at[1 - no]!;
    const items: MenuItem[] = [
      { label: 'Open', note: 'Enter', icon: 'open', run: () => this.all()[no]!.enter(r) },
      { label: 'Open on the other side', icon: 'comp', run: r.folder ? () => other.set(gone(a, r.path)) : null },
      { label: 'Copy to the other side', note: 'F5', icon: 'copy', line: true, run: this.why() ? null : () => this.copy() },
    ];
    this.shell.menu(e.event, items);
  }
  private hold(): void {
    const f = this.from()!;
    const a = f.at();
    const paths = [...f.chosen()].map((r) => r.path);
    if (!a || !paths.length) return;
    const files = [...f.chosen()].every((r) => r.file) ? paths.length : undefined;
    this.copying.hold(this.u().source(a, paths, files));
  }
  private async put(): Promise<void> {
    const h = this.copying.held();
    const f = this.from()!;
    const at = f.at();
    if (!h || !at) return;
    await this.u().copyTo(h, at, f.called());
  }
  protected key(e: KeyboardEvent): void {
    const list = (e.target as HTMLElement).getAttribute('role') === 'grid';
    const ctrl = (e.ctrlKey || e.metaKey) && !e.shiftKey && !e.altKey;
    if (e.key === 'F5') void this.copy();
    else if (e.altKey && e.key === 'ArrowUp') {
      const a = this.from()?.at();
      if (a) this.u().sides.at[this.u().sides.on()].set(gone(a, aboveOf(pathIn(a))));
    }
    // Shift+Tab still leaves the lists, so that nobody is caught in them
    else if (list && e.key === 'Tab' && !e.shiftKey) this.to()?.focus();
    else if (list && ctrl && e.key.toLowerCase() === 'c') this.hold();
    else if (list && ctrl && e.key.toLowerCase() === 'v') void this.put();
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
