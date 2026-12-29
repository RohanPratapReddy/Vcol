import { Injectable, effect, signal } from '@angular/core';

export type Theme = 'system' | 'light' | 'dark';

interface Stored {
  readonly theme: Theme;
  readonly side: boolean;
  readonly width: number;
  readonly pin: boolean;
}

const NAME = 'vcol-app';
const FIRST: Stored = { theme: 'system', side: true, width: 240, pin: false };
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
  readonly pinMenu = signal(this.stored.pin);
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
      const all: Stored = { theme: this.theme(), side: this.side(), width: this.width(), pin: this.pinMenu() };
      document.cookie = `${NAME}=${encodeURIComponent(JSON.stringify(all))}; path=/; max-age=31536000; samesite=strict`;
    });
  }

  dark(): boolean {
    const t = this.theme();
    return t === 'dark' || (t === 'system' && this.systemDark());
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
    this.pinMenu.set(FIRST.pin);
  }
}

function read(): Stored {
  try {
    const raw = document.cookie.split('; ').find((c) => c.startsWith(`${NAME}=`));
    if (!raw) return FIRST;
    const x = JSON.parse(decodeURIComponent(raw.slice(NAME.length + 1))) as Partial<Stored>;
    return {
      theme: x.theme === 'light' || x.theme === 'dark' ? x.theme : 'system',
      side: x.side !== false,
      width: typeof x.width === 'number' && x.width >= SIDE.least && x.width <= SIDE.most ? x.width : FIRST.width,
      pin: x.pin === true,
    };
  } catch {
    return FIRST;
  }
}
