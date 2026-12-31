import { Injectable, computed, inject, signal } from '@angular/core';
import { Shell } from '../../../packages/common/frame/shell';
import { messageOf } from '../../../packages/common/wire/connection';
import { Link, Place, Terminal, aboveOf, nameOf } from '../../../packages/common/wire/link';
import { Hub, same } from '../state';
import { Screen } from './screen';

let numbers = 0;
/** One `vcol tui`. It goes on while other pages are looked at. */
export class Session {
  readonly no = ++numbers;
  readonly title: string;
  readonly over = signal<string | null>(null);
  readonly screen: Screen;
  private readonly line: Terminal;
  private cols = 100;
  private rows = 30;
  private heard: (() => void) | null = null;
  /** The first picture is there: from now on it takes keys. */
  readonly ready: Promise<void>;
  constructor(
    link: Link,
    readonly at: Place,
    name: string,
    readonly ask: boolean,
  ) {
    this.title = name;
    this.ready = new Promise((ok) => (this.heard = ok));
    this.screen = new Screen(this.cols, this.rows, (t) => this.keys(t), () => (document.documentElement.dataset['theme'] === 'dark' ? '#15181b' : '#ffffff'));
    this.line = link.terminal({
      at, ask, cols: this.cols, rows: this.rows,
      said: (b) => {
        this.screen.feed(b);
        this.heard?.();
      },
    });
    this.line.over.then(() => this.over.set('It has ended.'), (e: unknown) => this.over.set(messageOf(e))).finally(() => this.heard?.());
  }
  keys(t: string): void {
    if (this.over() === null) this.line.keys(t);
  }
  paste(t: string): void {
    // the end of a paste must not stand inside of it
    const clean = t.replace(/\x1b/g, '');
    this.keys(this.screen.pastes ? `\x1b[200~${clean}\x1b[201~` : clean.replace(/\r?\n/g, ' '));
  }
  size(cols: number, rows: number): void {
    if (cols === this.cols && rows === this.rows) return;
    this.cols = cols;
    this.rows = rows;
    this.screen.size(cols, rows);
    if (this.over() === null) this.line.size(cols, rows);
  }
  end(): void {
    if (this.over() === null) this.line.end();
  }
}

@Injectable({ providedIn: 'root' })
export class Sessions {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  private readonly hub = inject(Hub);
  readonly all = signal<readonly Session[]>([]);
  readonly now = signal<Session | null>(null);
  readonly alive = computed(() => this.all().filter((s) => s.over() === null));

  open(at: Place): Session {
    const s = new Session(this.link, at, at.path ? nameOf(at.path) : this.shell.folderName(at.folder) || 'Terminal', this.hub.settings().mode === 'ask');
    this.all.update((all) => [...all, s]);
    this.now.set(s);
    return s;
  }
  close(s: Session): void {
    s.end();
    this.all.update((all) => all.filter((x) => x !== s));
    if (this.now() === s) this.now.set(this.all().at(-1) ?? null);
  }
  /** One that stands where the command means its files; a new one when there is none. */
  for(at: Place): Session {
    const folder = { folder: at.folder, path: aboveOf(at.path) };
    const s = this.alive().find((x) => same(x.at, at) || same(x.at, folder)) ?? this.open(at.path ? folder : at);
    this.now.set(s);
    return s;
  }
  /** The command stands in the line; Enter is left to the person. */
  async type(command: string, at: Place): Promise<Session> {
    const s = this.for(at);
    await s.ready;
    s.paste(command.replace(/^vcol\s+/, ''));
    this.hub.ran(command);
    return s;
  }
}
