import { Injectable, Type, computed, effect, inject, signal, untracked } from '@angular/core';
import type { MenuItem } from '../ui/menu';
import { CODE, VcolError, messageOf } from '../wire/connection';
import { Link, Place } from '../wire/link';
import { LookKeeper, Looks, Where, looksOf, sameLooks, showLooks } from './look';
import { Joined, Page, Use } from './use';

export interface Question {
  readonly title: string;
  readonly lines?: readonly string[];
  /** [what it is called, whether it is the usual way]. The answer is the number of the button, -1 when it was closed. */
  readonly buttons: readonly (readonly [string, boolean?])[];
}
interface Over {
  readonly view: Type<unknown>;
  readonly inputs: Readonly<Record<string, unknown>>;
  readonly done: (v: unknown) => void;
}
/** Something is wrong with a file, a drive or the program itself. A click that was refused is none: that is said at once, and over. */
export interface Problem {
  readonly at: number;
  readonly text: string;
  /** The file, or the page where it happened. */
  readonly of: string;
  readonly advice: string;
  /** Where it was; its page may be closed by now. */
  readonly page: Page | null;
}
/** Codes of the service that speak of a fault (backend/utils/utils.h), and what the person can do. */
const FAULTS: ReadonlyMap<number, string> = new Map([
  [-5, 'Look whether the drive is still connected, then try again.'],
  [-7, 'Make room on the drive, then try again.'],
  [-8, 'Go back to a kept version of the file, or take another copy of it.'],
  [-15, 'Try again. If it happens again, close Vcol and start it once more.'],
]);
/** What was asked for could not be done with this file: only long work that ended so is kept in the list. */
const UNFIT: ReadonlyMap<number, string> = new Map([
  [-9, 'Look whether it is the right file: its columns are not the expected ones.'],
  [-10, 'Correct the value that is named, then do it again.'],
  [-11, 'It is larger than allowed. Do it in smaller parts.'],
]);
const adviceOf = (e: unknown, work = false): string | undefined => (e instanceof VcolError ? (e.message === 'stopped' ? undefined : FAULTS.get(e.code) ?? (work ? UNFIT.get(e.code) : undefined)) : FAULTS.get(-15));
/** Long work that goes on beside the pages. */
export interface Job {
  readonly no: number;
  readonly use: string;
  readonly name: string;
  readonly at: number;
  readonly state: 'runs' | 'done' | 'stopped' | 'failed';
  readonly done: number;
  readonly total: number;
  readonly text: string;
  readonly stop: () => void;
  readonly show?: () => void;
}

const LOOK = 'vcol-look';
/** How the window looks. No name of a file is ever in it. */
interface Look {
  /** From before settings.json had it: also there when nobody had chosen it. */
  readonly theme?: 'light' | 'dark';
  readonly looks?: Readonly<Record<string, unknown>>;
  readonly where?: Where;
  readonly left?: boolean;
  readonly right?: boolean;
}
function kept(): Look {
  const m = new RegExp(`(?:^|; )${LOOK}=([^;]*)`).exec(document.cookie);
  try {
    return m ? (JSON.parse(decodeURIComponent(m[1]!)) as Look) : {};
  } catch {
    return {};
  }
}

/** What all uses share: the tabs, the panes, windows over the page, messages. */
@Injectable({ providedIn: 'root' })
export class Shell {
  private readonly link = inject(Link);
  private readonly look = kept();
  readonly uses = signal<readonly Use[]>([]);
  readonly use = signal<Use | null>(null);
  /** The window has all uses in it. */
  readonly joined = signal<Joined | null>(null);
  readonly pages = signal<readonly Page[]>([]);
  readonly now = signal<Page | null>(null);
  private readonly system = matchMedia('(prefers-color-scheme: dark)');
  private readonly dark = signal(this.system.matches);
  /** Theme, colours and sizes: the same in all windows of Vcol, and kept in settings.json. */
  readonly looks = signal<Looks>(looksOf(this.look.looks ?? { theme: this.look.theme === (this.system.matches ? 'dark' : 'light') ? 'system' : this.look.theme }));
  /** What is seen now, also when the theme is that of the computer. */
  readonly theme = computed<'light' | 'dark'>(() => {
    const t = this.looks().theme;
    return t === 'system' ? (this.dark() ? 'dark' : 'light') : t;
  });
  private readonly keeper = new LookKeeper(
    (ask) => this.link.settings(ask),
    this.looks(),
    this.look.where,
    (l) => this.wear(l),
    () => this.show(),
    (e) => e instanceof VcolError && e.code === CODE.LOST,
  );
  /** Too narrow for three parts side by side: the list and the details lie over the page, one at a time, and only when they are asked for. */
  private readonly slim = matchMedia('(max-width: 900px)');
  readonly narrow = signal(this.slim.matches);
  /** How the two parts are when there is room. */
  private wide = { left: this.look.left ?? true, right: this.look.right ?? true };
  readonly left = signal(!this.slim.matches && this.wide.left);
  readonly right = signal(!this.slim.matches && this.wide.right);
  readonly below = signal(false);
  readonly over = signal<readonly Over[]>([]);
  readonly menuAt = signal<{ readonly x: number; readonly y: number; readonly items: readonly MenuItem[] } | null>(null);
  readonly toast = signal<{ readonly text: string; readonly word?: string; readonly run?: () => void } | null>(null);
  readonly problems = signal<readonly Problem[]>([]);
  /** The list of them is shown, also where the terminal stands below the page. */
  readonly listed = signal(false);
  readonly jobs = signal<readonly Job[]>([]);
  readonly going = computed(() => this.jobs().filter((j) => j.state === 'runs').length);
  /** Copies of files of this computer that were changed and not saved back. */
  readonly kept = signal(0);
  private jobNo = 0;
  private timer = 0;

  constructor() {
    this.show();
    this.system.addEventListener('change', (e) => this.dark.set(e.matches));
    effect(() => {
      if (this.link.ready()) untracked(() => void this.keeper.begin());
    });
    // it may have been changed in an editor, or by another window, meanwhile
    addEventListener('focus', () => this.link.ready() && void this.keeper.begin());
    this.slim.addEventListener('change', (e) => {
      this.narrow.set(e.matches);
      this.left.set(!e.matches && this.wide.left);
      this.right.set(!e.matches && this.wide.right);
    });
  }

  private show(): void {
    showLooks(this.looks());
    if (!this.narrow()) this.wide = { left: this.left(), right: this.right() };
    const v: Look = { looks: { ...this.looks() }, where: this.keeper.where, ...this.wide };
    document.cookie = `${LOOK}=${encodeURIComponent(JSON.stringify(v))}; path=/; max-age=31536000; samesite=strict`;
  }
  turnTheme(): void {
    this.dress({ theme: this.theme() === 'dark' ? 'light' : 'dark' });
  }
  private wear(l: Looks): void {
    this.looks.set(l);
    this.show();
  }
  /** Somebody has chosen how it looks. */
  dress(v: Partial<Looks>): void {
    const l = { ...this.looks(), ...v };
    if (sameLooks(l, this.looks())) return;
    this.wear(l);
    this.keeper.change(l);
  }
  /** Nothing has been brought together with settings.json yet: what an app kept for itself may still go in. */
  get fresh(): boolean {
    return !this.look.where;
  }
  turn(what: 'left' | 'right' | 'below'): void {
    this[what].update((v) => !v);
    if (this.narrow() && what !== 'below' && this[what]()) this[what === 'left' ? 'right' : 'left'].set(false);
    this.show();
  }
  /** Only the page, or everything again. */
  turnAll(): void {
    const any = this.left() || this.right() || this.below();
    this.left.set(!any);
    this.right.set(!any && !this.narrow());
    this.below.set(false);
    this.show();
  }

  /** Shows a page; one with this key that is there already comes to the front. */
  open(p: Page): Page {
    const there = this.pages().find((x) => x.use === p.use && x.key === p.key);
    const page = there ?? p;
    if (!there) this.pages.update((all) => [...all, p]);
    this.go(page);
    return page;
  }
  /** Each page keeps its own words for the last line of the window. */
  private front(p: Page | null): void {
    const old = this.now();
    if (p === old) return;
    if (old) old.said = old.use.status();
    this.now.set(p);
    const said = p?.said ?? p?.use.usual();
    if (p && said != null) p.use.status.set(said);
    // its first page looks by itself; whoever comes in through another one needs the list, too
    if (p && !p.use.begun) {
      p.use.begun = true;
      if (!['start', 'all'].includes(p.key)) void p.use.look();
    }
  }
  go(p: Page): void {
    this.front(p);
    this.use.set(p.use);
  }
  async close(p: Page, anyway = false): Promise<boolean> {
    if (!anyway && p.leaving && !(await p.leaving())) return false;
    const all = this.pages();
    const at = all.indexOf(p);
    if (at < 0) return true;
    const left = all.filter((x) => x !== p);
    this.pages.set(left);
    if (this.now() === p) {
      const next = left[at] ?? left[at - 1] ?? null;
      this.front(next);
      if (next) this.use.set(next.use);
      else p.use.home();
    }
    return true;
  }
  /** All pages of a use, when its file closes. */
  async closeAll(u: Use): Promise<boolean> {
    for (const p of this.pages().filter((x) => x.use === u)) if (p.leaving && !(await p.leaving())) return false;
    this.pages.update((all) => all.filter((x) => x.use !== u));
    if (this.now()?.use === u) this.front(this.pages()[0] ?? null);
    return true;
  }
  choose(u: Use): void {
    this.use.set(u);
    const last = [...this.pages()].reverse().find((p) => p.use === u);
    if (last) this.front(last);
    else u.home();
  }

  /** A window over the page; settles with what it says at its end, undefined when it was closed. */
  window<R>(view: Type<unknown>, inputs: Readonly<Record<string, unknown>> = {}): Promise<R | undefined> {
    return new Promise((ok) => this.over.update((all) => [...all, { view, inputs, done: (v) => ok(v as R | undefined) }]));
  }
  shut(value?: unknown): void {
    const top = this.over().at(-1);
    this.over.update((all) => all.slice(0, -1));
    top?.done(value);
  }
  menu(e: MouseEvent | { readonly clientX: number; readonly clientY: number }, items: readonly MenuItem[]): void {
    if (e instanceof Event) e.preventDefault();
    if (items.length) this.menuAt.set({ x: e.clientX, y: e.clientY, items });
  }
  say(text: string, word?: string, run?: () => void): void {
    clearTimeout(this.timer);
    this.toast.set({ text, word, run });
    this.timer = window.setTimeout(() => this.toast.set(null), 8000);
  }
  /** Another file is opened: what was said about the one of before goes with it. */
  hush(): void {
    clearTimeout(this.timer);
    this.toast.set(null);
  }
  /** Something went wrong: said once, and kept in the list below. */
  fail(e: unknown): void {
    if (e instanceof VcolError && e.quiet) return;
    const text = messageOf(e);
    const advice = adviceOf(e);
    if (advice) this.note(text, advice);
    this.say(text);
  }
  /** Into the list of problems, without a message over the page. The same one again only gets the new time. */
  note(text: string, advice: string, of?: string): void {
    const page = this.now();
    this.problems.update((all) => {
      const old = all.find((p) => p.text === text);
      const p = old && !of ? { ...old, at: Date.now() } : { at: Date.now(), text, advice, page, of: of ?? page?.title() ?? '' };
      return [p, ...all.filter((x) => x !== old)].slice(0, 200);
    });
  }
  /** Off the list: the person has seen it. */
  settle(p?: Problem): void {
    this.problems.update((all) => (p ? all.filter((x) => x !== p) : []));
  }
  /** Runs it and says what went wrong. undefined: it did not work. */
  async try<R>(f: () => Promise<R>): Promise<R | undefined> {
    try {
      return await f();
    } catch (e) {
      this.fail(e);
      return undefined;
    }
  }

  async job<R>(use: string, name: string, f: (stop: AbortSignal, on: (done: number, total: number) => void) => Promise<R>, show?: () => void): Promise<R> {
    const c = new AbortController();
    const no = ++this.jobNo;
    const put = (v: Partial<Job>): void => this.jobs.update((all) => all.map((j) => (j.no === no ? { ...j, ...v } : j)));
    this.toast.set(null); // what was said about earlier work
    this.jobs.update((all) => [{ no, use, name, at: Date.now(), state: 'runs' as const, done: 0, total: 0, text: '', stop: () => c.abort(), show }, ...all].slice(0, 100));
    try {
      const r = await f(c.signal, (done, total) => put({ done, total }));
      put({ state: 'done' });
      return r;
    } catch (e) {
      const ended = c.signal.aborted || (e instanceof VcolError && e.code === CODE.STOPPED);
      put({ state: ended ? 'stopped' : 'failed', text: ended ? '' : messageOf(e) });
      const advice = ended || (e instanceof VcolError && e.quiet) ? undefined : adviceOf(e, true);
      if (advice) this.note(messageOf(e), advice, name);
      throw e;
    }
  }

  /** Shows a file that no use takes. */
  other: ((at: Place) => Promise<void>) | null = null;
  /** Shows the versions of any file. `keep`: keeps it as it is now. */
  older: ((at: Place, keep?: boolean) => Promise<void>) | null = null;
  /** Files that were named when the program began. */
  arrive(files: readonly Place[]): void {
    void (async () => {
      for (const f of files) {
        let open = false;
        for (const u of this.uses()) if ((open = (await this.try(() => u.openFile(f))) ?? true)) break;
        if (!open) await this.other?.(f);
      }
    })();
  }
  folderName(n: number): string {
    return this.link.folderName(n);
  }
}
