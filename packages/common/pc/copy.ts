import { Injectable, computed, inject, signal } from '@angular/core';
import { count, plural } from '../data';
import { Shell } from '../frame/shell';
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

/** Copying between this computer and files of Vcol: how it is done is said beforehand, then it is a job, and its end says what was not copied. Nothing is looked for in advance: see rights-check.md. */
@Injectable({ providedIn: 'root' })
export class Copying {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  private readonly pc = inject(Computer);
  readonly can = computed(() => this.pc.knows('copy'));
  /** What was taken with Ctrl+C. */
  readonly held = signal<Omit<Wanted, 'to' | 'inside' | 'called'> | null>(null);
  /** Grows with every copy, so that lists look again. */
  readonly done = signal(0);

  hold(w: Omit<Wanted, 'to' | 'inside' | 'called'>): void {
    if (!w.names.length) return;
    this.held.set(w);
    this.shell.say(`${plural(w.names.length, 'thing')} ready to be copied. Ctrl+V puts ${w.names.length === 1 ? 'it' : 'them'} where you are then`);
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
    const r = await this.shell.try(() => this.shell.job(use, `Copy ${what} to ${w.called}`, (stop, on) => this.link.use<Copied>('pc', w.from, { do: 'copy', ...ask, ...a }, { to: w.to, stop, on: (p) => on(p.done, p.total) })));
    // what was finished before a stop or an error is there, too
    this.done.update((n) => n + 1);
    if (!r) return false;
    const not = r.notes.length + (r.notes_more ?? 0);
    const as = r.left === 1 ? 'it was' : 'they were';
    const good = r.files ? `${plural(r.files, 'file')} copied to ${w.called}${r.compared === r.files ? ' and compared' : ', not compared'}${r.left ? `, ${count(r.left)} left as ${as}` : ''}` : r.left ? `Nothing copied: ${count(r.left)} left as ${as}` : `Nothing copied to ${w.called}`;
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
