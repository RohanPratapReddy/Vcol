import { keep, kept } from './keep';
import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { CODE, Connection, VcolError } from '../wire/connection';
import { ACTIONS, ActionId, keyOf, problemOf } from './keys';
import { Colours, LookKeeper, Looks, OWN_COLOURS, Own, SIZES, Size, Theme, Where, looksOf, showLooks } from './look';
export { OWN_COLOURS, SIZES } from './look';
export type { ColourName, Colours, Size, Theme } from './look';

interface Stored {
  readonly theme: Theme;
  readonly side: boolean;
  readonly width: number;
  /** Where the list stands. */
  readonly at: 'left' | 'right';
  readonly pin: boolean;
  readonly size: Size;
  readonly code: Size;
  readonly colours: Colours;
  readonly own: Own;
  readonly where?: Where;
  /** The results open by themselves when something runs. */
  readonly panels: boolean;
  readonly bars: boolean;
  /** Tells on the desktop how a job ended when the page is not looked at. */
  readonly tell: boolean;
  /** A normal tab is all right: the notice about it stays away. */
  readonly tab: boolean;
  /** Only those that differ from the delivered ones. */
  readonly keys: Readonly<Partial<Record<ActionId, string>>>;
}

const NAME = 'vcol-app';
const FIRST: Stored = { theme: 'system', side: true, width: 240, at: 'left', pin: false, size: 'normal', code: 'normal', colours: 'standard', own: {}, panels: true, bars: false, tell: false, tab: false, keys: {} };
export const SIDE = { least: 180, most: 520, first: FIRST.width } as const;

/**
 * How the app looks, for this person on this computer.
 *
 * In a cookie, not in localStorage: the service gets a new port each time, and only cookies are shared between ports. Every program on
 * 127.0.0.1 sees it, so nothing about files or data may ever go in here. Theme, colours and sizes are kept in settings.json, for all
 * windows of Vcol (look.ts); here is only the copy for the next start.
 */
@Injectable({ providedIn: 'root' })
export class Prefs {
  private readonly stored = read();
  readonly theme = signal<Theme>(this.stored.theme);
  readonly side = signal(this.stored.side);
  readonly width = signal(this.stored.width);
  readonly at = signal(this.stored.at);
  readonly pinMenu = signal(this.stored.pin);
  readonly size = signal(this.stored.size);
  readonly code = signal(this.stored.code);
  readonly colours = signal(this.stored.colours);
  readonly own = signal(this.stored.own);
  readonly panels = signal(this.stored.panels);
  readonly bars = signal(this.stored.bars);
  readonly tell = signal(this.stored.tell);
  readonly tab = signal(this.stored.tab);
  readonly keys = signal(this.stored.keys);
  readonly looks = computed<Looks>(() => ({ theme: this.theme(), colours: this.colours(), own: this.own(), size: this.size(), code: this.code() }));
  /** Inside the hub the window around it does this for all its parts. */
  led = false;
  private readonly link = inject(Connection);
  private readonly where = signal<Where>(this.stored.where);
  private readonly keeper: LookKeeper = new LookKeeper(
    (ask) => this.link.settings(ask),
    looksOf({ ...this.stored }),
    this.stored.where,
    (l) => this.wear(l),
    () => this.where.set(this.keeper.where),
    (e) => e instanceof VcolError && e.code === CODE.LOST,
  );
  private readonly system = matchMedia('(prefers-color-scheme: dark)');
  private readonly systemDark = signal(this.system.matches);

  constructor() {
    this.system.addEventListener('change', (e) => this.systemDark.set(e.matches));
    effect(() => {
      if (this.link.ready() && !this.led) untracked(() => void this.keeper.begin());
    });
    // it may have been changed in an editor, or by another window, meanwhile
    addEventListener('focus', () => this.link.ready() && !this.led && void this.keeper.begin());
    effect(() => {
      const l = this.looks();
      document.documentElement.dataset['bars'] = this.bars() ? 'on' : 'off';
      showLooks(l);
      if (!this.led) untracked(() => this.keeper.change(l));
    });
    effect(() => {
      const all: Stored = { theme: this.theme(), side: this.side(), width: this.width(), at: this.at(), pin: this.pinMenu(), size: this.size(), code: this.code(), colours: this.colours(), own: this.own(), where: this.where(), panels: this.panels(), bars: this.bars(), tell: this.tell(), tab: this.tab(), keys: this.keys() };
      keep(NAME, JSON.stringify(all));
    });
  }

  wear(l: Looks): void {
    this.theme.set(l.theme);
    this.colours.set(l.colours);
    this.own.set(l.own);
    this.size.set(l.size);
    this.code.set(l.code);
  }

  dark(): boolean {
    const t = this.theme();
    return t === 'dark' || (t === 'system' && this.systemDark());
  }

  /** The key of an action, as it stands behind its name. */
  key(id: ActionId): string {
    return keyOf(this.keys(), id);
  }

  turn(): void {
    this.theme.set(this.dark() ? 'light' : 'dark');
  }

  resize(width: number): void {
    this.width.set(Math.round(Math.max(SIDE.least, Math.min(SIDE.most, width))));
  }

  reset(): void {
    this.side.set(FIRST.side);
    this.width.set(FIRST.width);
    this.at.set(FIRST.at);
    this.pinMenu.set(FIRST.pin);
  }
}

function read(): Stored {
  try {
    const raw = kept(NAME);
    if (!raw) return FIRST;
    const x = JSON.parse(raw) as Partial<Stored>;
    return {
      ...looksOf(x as Readonly<Record<string, unknown>>),
      where: x.where === 'file' || x.where === 'due' || x.where === 'here' ? x.where : undefined,
      side: x.side !== false,
      width: typeof x.width === 'number' && x.width >= SIDE.least && x.width <= SIDE.most ? x.width : FIRST.width,
      at: x.at === 'right' ? 'right' : 'left',
      pin: x.pin === true,
      panels: x.panels !== false,
      bars: x.bars === true,
      tell: x.tell === true,
      tab: x.tab === true,
      keys: Object.fromEntries(ACTIONS.flatMap((a) => (typeof x.keys?.[a.id] === 'string' && !problemOf(x.keys[a.id]!) ? [[a.id, x.keys[a.id]!]] : []))),
    };
  } catch {
    return FIRST;
  }
}
