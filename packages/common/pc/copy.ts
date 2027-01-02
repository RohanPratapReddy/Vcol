import { Injectable, computed, inject, signal } from '@angular/core';
import { count, plural } from '../data';
import { Shell } from '../frame/shell';
import { CODE, VcolError } from '../wire/connection';
import { Link, Place, nameOf } from '../wire/link';
import { Computer } from './computer';
import type { At } from './drives';

/** What goes where. One of the two sides is a drive or a folder of this computer; the other may be a file system or an archive. */
export interface Wanted {
  /** The folder in which the names are, or the file of Vcol out of which they come. */
  readonly from: At;
  /** They come out of a file of Vcol: the names are whole paths in it. */
  readonly out?: boolean;
  readonly names: readonly string[];
  /** The folder they go to, or the file of Vcol. */
  readonly to: Place;
  /** They go into a file of Vcol: the folder in it. */
  readonly inside?: string;
  /** How the target is called in sentences. */
  readonly called: string;
  /** How many files were chosen, when nothing else was: more that come along are their versions. */
  readonly files?: number;
  /** Nothing can be there yet: nobody is asked. */
  readonly fresh?: boolean;
}
/** What is done with names that are there already. Said once, for all of them, before anything is looked at. */
export type There = 'leave' | 'both' | 'newer' | 'replace';
export interface Rule {
  readonly there: There;
  readonly compare: boolean;
  /** Files that lie in a cloud stay there. */
  readonly cloud?: 'leave';
}
export interface Copied {
  readonly files: number;
  readonly bytes: number;
  readonly compared: number;
  readonly left: number;
  readonly left_names?: readonly string[];
  readonly left_more?: number;
  readonly notes: readonly { readonly path: string; readonly error: string }[];
  readonly notes_more?: number;
  readonly lost?: readonly string[];
}
/** True of every copy, so nobody is told because of it alone. */
const ALWAYS = 'who owns them';

/** What was taken, and where from. */
export type Held = Omit<Wanted, 'to' | 'inside' | 'called'>;
/** One copy on its way. */
export interface Going {
  readonly word: string;
  readonly to: Place;
  readonly done: number;
  readonly total: number;
  readonly stop: () => void;
}

/** Copying between this computer and files of Vcol: how it is done is said beforehand, then it is a job, and its end says what was not copied. Nothing is looked for in advance: see rights-check.md. */
@Injectable({ providedIn: 'root' })
export class Copying {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  private readonly pc = inject(Computer);
  readonly can = computed(() => this.pc.knows('copy'));
  /** What was taken with Ctrl+C. */
  readonly held = signal<Held | null>(null);
  /** What is being copied now, for the pages where it began and where it goes to. */
  readonly now = signal<readonly Going[]>([]);
  /** Work in a file of Vcol of which the service can tell no part and that it does not stop: only said, once it takes longer. */
  readonly busy = signal('');
  async during<R>(word: string, f: () => Promise<R>): Promise<R> {
    const t = window.setTimeout(() => this.busy.set(word), 500);
    try {
      return await f();
    } finally {
      clearTimeout(t);
      this.busy.set('');
    }
  }
  /** Grows with every copy, so that lists look again. */
  readonly done = signal(0);

  hold(w: Held): void {
    if (!w.names.length) return;
    this.held.set(w);
    this.shell.say(`${plural(w.names.length, 'thing')} ready to be copied. Open a folder and press Ctrl+V there`);
  }
  async start(use: string, w: Wanted): Promise<boolean> {
    const what = w.names.length === 1 ? nameOf(w.names[0]!) : plural(w.names.length, 'thing');
    const ask = { names: w.names, ...(w.out ? { out: true } : {}), ...(w.inside === undefined ? {} : { inside: w.inside }) };
    let a: Rule | undefined = { there: 'leave', compare: true };
    if (!w.fresh) {
      const { RuleWindow } = await import('./plan');
      a = await this.shell.window<Rule>(RuleWindow, { what, called: w.called, drive: !w.out });
      if (!a) return false;
    }
    const word = `Copy ${what} to ${w.called}`;
    const c = new AbortController();
    let mine: Going = { word, to: w.to, done: 0, total: 0, stop: () => c.abort() };
    const put = (g: Going | null): void => {
      const was = mine;
      if (g) mine = g;
      this.now.update((all) => (g ? (all.includes(was) ? all.map((x) => (x === was ? g : x)) : [...all, g]) : all.filter((x) => x !== was)));
    };
    put(mine);
    let r: Copied | undefined;
    await this.shell.try(() => this.shell.job(use, word, async (stop, on) => {
      stop.addEventListener('abort', () => c.abort());
      r = await this.link.use<Copied>('pc', w.from, { do: 'copy', ...ask, ...a }, { to: w.to, stop: c.signal, on: (p) => (on(p.done, p.total), put({ ...mine, done: p.done, total: p.total })) });
      // the service tells what was finished before; among the jobs it is a stopped one all the same
      if (c.signal.aborted) throw new VcolError(CODE.STOPPED, 'Stopped.');
    }));
    put(null);
    // it came to its end, and yet nothing is there: among the jobs that is no "done"
    if (r && !r.files && !r.left && r.notes.length && !c.signal.aborted) this.shell.jobs.update((all) => all.map((j) => (j.name === word && j.state === 'done' ? { ...j, state: 'failed', text: `no file copied. ${r!.notes[0]!.error}` } : j)));
    // what was finished before a stop or an error is there, too
    this.done.update((n) => n + 1);
    if (c.signal.aborted) {
      this.shell.say(!r ? 'Stopped. What was finished before is there, whole' : r.files ? `Stopped. ${plural(r.files, 'file')} ${r.files === 1 ? 'was' : 'were'} copied before that, whole` : 'Stopped. No file was copied');
      return true;
    }
    if (!r) return false;
    const not = r.notes.length + (r.notes_more ?? 0);
    const as = r.left === 1 ? 'it was' : 'they were';
    // a file that has versions brings them along
    const kept = !not && !r.left && !!w.files && r.files > w.files;
    const which = kept ? `${w.files === 1 ? what : plural(w.files!, 'file')} and ${w.files === 1 ? 'its' : 'their'} versions` : plural(r.files, 'file');
    // with its changes beside it (.wal) there is no single file to compare with
    const open = r.files - r.compared;
    const same = !open ? ' and compared' : !a.compare ? ', not compared' : `, ${r.files === 1 ? '' : `${count(open)} `}not compared because ${open === 1 ? 'it has' : 'they have'} open changes, which are in the copy`;
    const good = r.files ? `${which} copied to ${w.called}${same}${r.left ? `, ${count(r.left)} left as ${as}` : ''}` : r.left ? `No file copied: ${count(r.left)} left as ${as}` : `No file copied to ${w.called}`;
    const lost = (r.lost ?? []).filter((l) => !l.startsWith(ALWAYS));
    const all = async (): Promise<unknown> => {
      const { CopiedWindow } = await import('./plan');
      return this.shell.window(CopiedWindow, { r, lost, good });
    };
    if (not) await all();
    else if (!r.files && !r.left) this.shell.say(`Copied to ${w.called}`);
    else if (r.left || lost.length) this.shell.say(good, 'More', () => void all());
    else this.shell.say(good);
    return true;
  }
}

/** The keys belong to the list of files, not to a field beside it. */
export const onList = (e: KeyboardEvent): boolean => ['grid', 'listbox', 'option'].includes((e.target as HTMLElement).getAttribute('role') ?? '');
