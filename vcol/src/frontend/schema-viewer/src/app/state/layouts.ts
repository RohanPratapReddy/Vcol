import { Injectable, computed, inject, signal } from '@angular/core';
import { keep, kept } from './keep';
import { Prefs, SIDE } from './prefs';
import { SHARE, Workspace } from './workspace';

/** Where everything stands. Nothing of a file is in it: like the settings it lies in a cookie. */
export interface Layout {
  readonly name: string;
  readonly side: boolean;
  readonly at: 'left' | 'right';
  readonly width: number;
  readonly pin: boolean;
  readonly value: boolean;
  readonly results: boolean;
  readonly details: boolean;
  /** Two tables, and how much of the place the first one has. */
  readonly two: 'row' | 'column' | null;
  readonly share: number;
}

const COOKIE = 'vcol-layouts';
/** A browser keeps about 4096 bytes in one cookie. */
const ROOM = 3800;
export const NAME_MOST = 40;

@Injectable({ providedIn: 'root' })
export class Layouts {
  private readonly prefs = inject(Prefs);
  private readonly work = inject(Workspace);
  readonly all = signal<readonly Layout[]>(read());
  /** The window with the names is open. */
  readonly naming = signal(false);

  private readonly present = computed<Omit<Layout, 'name'>>(() => {
    const b = this.work.beside();
    const w = this.work;
    return { side: this.prefs.side(), at: this.prefs.at(), width: this.prefs.width(), pin: this.prefs.pinMenu(), value: w.valueOpen(), results: w.resultsOpen(), details: w.detailsOpen(), two: b ? (b.row ? 'row' : 'column') : null, share: b?.share ?? SHARE.first };
  });
  /** The saved one that everything stands like now. */
  readonly now = computed(() => {
    const now = JSON.stringify(this.present());
    return this.all().find(({ name: _, ...l }) => JSON.stringify(l) === now)?.name ?? null;
  });

  use(l: Layout): void {
    this.prefs.side.set(l.side);
    this.prefs.at.set(l.at);
    this.prefs.resize(l.width);
    this.prefs.pinMenu.set(l.pin);
    this.work.valueOpen.set(l.value);
    this.work.resultsOpen.set(l.results);
    this.work.detailsOpen.set(l.details);
    if (!l.two) {
      this.work.beside.set(null);
      return;
    }
    const b = this.work.beside();
    const t = this.work.tab() ?? this.work.tables().at(-1);
    if (b) this.work.beside.set({ ...b, row: l.two === 'row', share: l.share });
    else if (t) {
      const area = this.work.area();
      const shown = this.work.now();
      this.work.put(t, l.two === 'row' ? 'left' : 'top');
      this.work.share(l.share);
      // a layout moves things, it does not leave the page or the text that somebody works on
      if (shown && shown !== t) this.work.show(shown);
      this.work.area.set(area);
    }
  }

  /** Why it cannot be saved under this name; null: it was. One with the same name is replaced. */
  save(name: string): string | null {
    const all = [...this.all().filter((l) => l.name !== name), { name, ...this.present() }].sort((a, b) => a.name.localeCompare(b.name));
    if (encodeURIComponent(packed(all)).length > ROOM) return 'There is no room for more layouts. Delete one first.';
    this.keep(all);
    return null;
  }

  remove(name: string): void {
    this.keep(this.all().filter((l) => l.name !== name));
  }

  standard(): void {
    this.prefs.reset();
    this.work.valueOpen.set(false);
    this.work.resultsOpen.set(false);
    this.work.detailsOpen.set(false);
    this.work.beside.set(null);
  }

  private keep(all: readonly Layout[]): void {
    this.all.set(all);
    keep(COOKIE, packed(all));
  }
}

/** Short, because the room is small: name, eight numbers. */
const packed = (all: readonly Layout[]): string =>
  all.map((l) => [encodeURIComponent(l.name), Number(l.side), l.at === 'right' ? 1 : 0, l.width, Number(l.pin), Number(l.value), Number(l.results), Number(l.details), l.two === 'row' ? 1 : l.two ? 2 : 0, l.share].join(' ')).join('\n');

function read(): readonly Layout[] {
  try {
    const raw = kept(COOKIE);
    if (!raw) return [];
    // every program on 127.0.0.1 can write cookies, so nothing in it is believed
    return raw.split('\n').flatMap((line) => {
      const [n = '', ...rest] = line.split(' ');
      const [side, at, width, pin, value, results, details, two, share] = rest.map(Number);
      const name = decodeURIComponent(n).slice(0, NAME_MOST);
      if (!name || rest.length !== 9 || !(width! >= SIDE.least && width! <= SIDE.most) || !(share! >= SHARE.least && share! <= SHARE.most)) return [];
      return [{ name, side: side === 1, at: at === 1 ? 'right' as const : 'left' as const, width: width!, pin: pin === 1, value: value === 1, results: results === 1, details: details === 1, two: two === 1 ? 'row' as const : two === 2 ? 'column' as const : null, share: share! }];
    });
  } catch {
    return [];
  }
}
