import { keep, kept } from './keep';
import { Injectable, effect, signal } from '@angular/core';
import { ACTIONS, ActionId, keyOf, problemOf } from './keys';

export type Theme = 'system' | 'light' | 'dark';
export const SIZES = ['small', 'normal', 'large', 'largest'] as const;
export type Size = (typeof SIZES)[number];
export type Colours = 'standard' | 'blind' | 'own';
/** The colours of code that a person can choose. */
export const OWN_COLOURS = [['command', 'Commands'], ['table', 'Tables'], ['number', 'Numbers'], ['text', 'Text'], ['program', 'Programs'], ['variable', 'Variables']] as const;
export type ColourName = (typeof OWN_COLOURS)[number][0];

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
  readonly own: Readonly<Partial<Record<ColourName, string>>>;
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
 * 127.0.0.1 sees it, so nothing about files or data may ever go in here.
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
  private readonly system = matchMedia('(prefers-color-scheme: dark)');
  private readonly systemDark = signal(this.system.matches);

  constructor() {
    this.system.addEventListener('change', (e) => this.systemDark.set(e.matches));
    effect(() => {
      const theme = this.theme();
      const root = document.documentElement;
      if (theme === 'system') delete root.dataset['theme'];
      else root.dataset['theme'] = theme;
    });
    effect(() => {
      const d = document.documentElement.dataset;
      d['size'] = this.size();
      d['code'] = this.code();
      d['colours'] = this.colours();
      d['bars'] = this.bars() ? 'on' : 'off';
      const style = document.documentElement.style;
      for (const [name] of OWN_COLOURS) {
        const c = this.colours() === 'own' ? this.own()[name] : undefined;
        if (c) style.setProperty(`--${name}`, c);
        else style.removeProperty(`--${name}`);
      }
    });
    effect(() => {
      const all: Stored = { theme: this.theme(), side: this.side(), width: this.width(), at: this.at(), pin: this.pinMenu(), size: this.size(), code: this.code(), colours: this.colours(), own: this.own(), panels: this.panels(), bars: this.bars(), tell: this.tell(), tab: this.tab(), keys: this.keys() };
      keep(NAME, JSON.stringify(all));
    });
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
      theme: x.theme === 'light' || x.theme === 'dark' ? x.theme : 'system',
      side: x.side !== false,
      width: typeof x.width === 'number' && x.width >= SIDE.least && x.width <= SIDE.most ? x.width : FIRST.width,
      at: x.at === 'right' ? 'right' : 'left',
      pin: x.pin === true,
      size: SIZES.includes(x.size!) ? x.size! : 'normal',
      code: SIZES.includes(x.code!) ? x.code! : 'normal',
      colours: x.colours === 'blind' || x.colours === 'own' ? x.colours : 'standard',
      own: Object.fromEntries(OWN_COLOURS.flatMap(([n]) => (/^#[0-9a-f]{6}$/.test(x.own?.[n] ?? '') ? [[n, x.own![n]!]] : []))),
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
