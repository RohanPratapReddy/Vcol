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
}
export const THERE = ['leave', 'both', 'newer', 'replace'] as const;
export type There = (typeof THERE)[number];
export interface Plan {
  readonly files: number;
  readonly folders: number;
  readonly bytes: number;
  readonly links: number;
  readonly room: number;
  readonly cloud: { readonly files: number; readonly bytes: number };
  readonly there: readonly string[];
  readonly there_more?: number;
  readonly cannot: readonly { readonly name: string; readonly why: string }[];
  readonly cannot_more?: number;
  readonly lost: readonly string[];
}
export interface Answer {
  readonly there: There;
  readonly each: Readonly<Record<string, There>>;
  readonly compare: boolean;
  /** Files that lie in a cloud stay there. */
  readonly cloud?: 'leave';
}
export interface Copied {
  readonly files: number;
  readonly bytes: number;
  readonly compared: number;
  readonly left: number;
  readonly notes: readonly { readonly path: string; readonly error: string }[];
  readonly notes_more?: number;
}
/** True of every copy, so nobody is asked because of it alone. A sentence that is not known here leads to the question. */
const ALWAYS = 'who owns them';
export const doubts = (p: Plan): boolean =>
  !!(p.there.length || p.cannot.length || p.cloud.files || p.lost.some((l) => !l.startsWith(ALWAYS)) || (p.room && p.bytes > p.room) || !(p.files + p.folders + p.links));

/** Copying between this computer and files of Vcol: looked at first, asked about once at most, then done as a job. */
@Injectable({ providedIn: 'root' })
export class Copying {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  private readonly pc = inject(Computer);
  readonly can = computed(() => this.pc.knows('copy') && this.pc.knows('plan'));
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
    const plan = await this.shell.try(() => this.shell.job(use, `Look what copying ${what} means`, (stop, on) => this.link.use<Plan>('pc', w.from, { do: 'plan', ...ask }, { to: w.to, stop, on: (p) => on(p.done, p.total) })));
    if (!plan) return false;
    let a: Answer | undefined = { there: 'leave', each: {}, compare: true };
    if (doubts(plan)) {
      const { PlanWindow } = await import('./plan');
      a = await this.shell.window<Answer>(PlanWindow, { plan, what, called: w.called });
      if (!a) return false;
    }
    const r = await this.shell.try(() => this.shell.job(use, `Copy ${what} to ${w.called}`, (stop, on) => this.link.use<Copied>('pc', w.from, { do: 'copy', ...ask, ...a }, { to: w.to, stop, on: (p) => on(p.done, p.total) })));
    // what was finished before a stop or an error is there, too
    this.done.update((n) => n + 1);
    if (!r) return false;
    const not = r.notes.length + (r.notes_more ?? 0);
    const good = `${plural(r.files, 'file')} copied to ${w.called}${r.files && r.compared === r.files ? ' and compared' : ', not compared'}${r.left ? `, ${count(r.left)} left as ${r.left === 1 ? 'it was' : 'they were'}` : ''}`;
    if (!not) this.shell.say(r.files || !r.left ? (r.files ? good : `Copied to ${w.called}`) : `Nothing copied: ${count(r.left)} left as ${r.left === 1 ? 'it was' : 'they were'}`);
    else {
      const { CopiedWindow } = await import('./plan');
      await this.shell.window(CopiedWindow, { notes: r.notes, not, good });
    }
    return true;
  }
}
