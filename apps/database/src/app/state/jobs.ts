import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { count, plural, size } from '../data/format';
import { CODE, Connection, VcolError, WorkName, WorkOptions, messageOf } from '../wire/connection';
import type { Fault, Progress } from '../wire/messages';
import type { OpenFile } from './files';

export type JobState = 'waiting' | 'running' | 'done' | 'stopped' | 'failed';

/** What can be done with a job that is over. */
export interface JobAction {
  readonly word: string;
  readonly run: () => void;
}

/** What the service keeps of a job, so that every page can go on with it. Plain data only. */
export interface JobNote<D = unknown> {
  readonly id: string;
  readonly kind: string;
  readonly name: string;
  /** Behind the numbers: "into orders", "to orders.csv". */
  readonly where?: string;
  /** What is true when it was stopped or has failed. */
  readonly nothing: string;
  /** The open file it belongs to. */
  readonly folder: number;
  readonly path: string;
  readonly data: D;
  /** What "Start again" needs. It is left out when the service would not keep so much. */
  readonly again?: unknown;
}

export interface JobPlan<D = unknown> extends Pick<JobNote<D>, 'kind' | 'name' | 'where' | 'nothing' | 'data' | 'again'> {
  /** Asks the service; gives what that has answered. */
  readonly work: (job: Job) => Promise<unknown>;
}

/** What all jobs of one kind have in common, also those that began in another page. */
export interface JobKind {
  /** The words for the end. */
  readonly said: (note: JobNote, answer: unknown) => string;
  readonly after: (job: Job) => JobAction | null;
  /** It is done. */
  readonly done?: (job: Job) => void;
}

const PHASES: Readonly<Record<Progress['phase'], string>> = { send: 'sending', fetch: 'fetching', wait: 'waiting for the connection to the server', look: 'looking at', read: 'reading', add: 'adding', write: 'writing' };
const inBytes = (p: Progress['phase'] | null): boolean => p === 'send' || p === 'fetch' || p === 'look';

/** One refused row in words, counted from 1 as a person counts. */
export const rowOf = (f: Fault): string => (f.given === undefined ? '' : `Row ${count(f.given + 1)}`);
export const whyOf = (f: Fault): string => {
  const values = Object.entries(f.values ?? {}).map(([k, v]) => `${k} ${v === null ? 'is empty' : `"${v}"`}`).join(', ');
  return [f.text, values].filter(Boolean).join(': ');
};

/** The engine counts rows from 0; where it has named the row, the words are made from that. */
function reason(e: VcolError): string {
  const f = e.faults[0];
  return f?.given === undefined ? e.message.replace(/\.$/, '') : `${rowOf(f)}: ${whyOf(f)}`;
}

/** Something that takes longer: it goes on while the person works, and can be stopped. */
export class Job {
  readonly state = signal<JobState>('waiting');
  readonly phase = signal<Progress['phase'] | 'send' | null>(null);
  readonly done = signal(0);
  readonly total = signal(0);
  readonly stopping = signal(false);
  /** The end in words. */
  readonly said = signal('');
  readonly faults = signal<readonly Fault[]>([]);
  readonly error = signal<VcolError | null>(null);
  /** Somebody has read how it ended. */
  readonly seen = signal(false);
  readonly over = computed(() => !['waiting', 'running'].includes(this.state()));
  readonly stop = new AbortController();
  /** The service has all it needs: from here on the page may go. */
  readonly handed = signal(false);
  private began = 0;
  private readonly left = signal(0);

  constructor(
    readonly id: number,
    public note: JobNote,
    private readonly link: Connection,
  ) {}

  /** 0 to 100, or null: nobody can tell. */
  readonly percent = computed(() => (this.done() && this.total() ? Math.floor((100 * this.done()) / this.total()) : null));

  readonly detail = computed(() => {
    if (this.stopping()) return 'stopping';
    const phase = this.phase();
    if (!phase) return 'waits until the work before it is done';
    const bytes = inBytes(phase);
    const n = (k: number): string => (bytes ? size(k) : count(k));
    const rows = bytes ? '' : ' rows';
    const how = this.done() && this.total() ? `${n(this.done())} of ${n(this.total())}${rows}` : this.done() ? `${n(this.done())}${rows}` : this.total() ? `${n(this.total())}${rows}` : '';
    const left = this.left();
    return [this.note.where, how ? `${PHASES[phase]} ${how}` : PHASES[phase], left > 1 ? `about ${left < 90 ? plural(left, 'second') : plural(Math.round(left / 60), 'minute')} left` : ''].filter(Boolean).join(', ');
  });

  step(phase: Progress['phase'], done: number, total: number): void {
    this.state.set('running');
    if (phase !== this.phase()) {
      this.phase.set(phase);
      this.began = Date.now();
      this.left.set(0);
    }
    this.done.set(done);
    this.total.set(total);
    const spent = (Date.now() - this.began) / 1000;
    // the first moments say nothing about the rest
    if (done && total && spent > 2) this.left.set(Math.ceil((spent * (total - done)) / done));
  }

  halt(): void {
    this.stopping.set(true);
    this.stop.abort();
  }

  /** One question of this job to the service. When the connection breaks, the work goes on there, and this waits until it can hear of it again. */
  async ask<R>(file: OpenFile, what: WorkName, o: Omit<WorkOptions, 'stop' | 'on' | 'note'> = {}): Promise<R | null> {
    if (!file.no()) throw new VcolError(CODE.LOST, 'No connection.', [], true);
    this.handed.set(true);
    try {
      return await this.link.work<R>(file.no(), what, { ...o, note: noteText(this.note), ...this.ears() });
    } catch (e) {
      return this.lost<R>(e);
    }
  }

  /** The same for work that began elsewhere. */
  async follow<R>(job: number): Promise<R | null> {
    this.handed.set(true);
    try {
      return await this.link.follow<R>(job, this.ears());
    } catch (e) {
      return this.lost<R>(e);
    }
  }

  private ears(): Pick<WorkOptions, 'stop' | 'on'> {
    return { stop: this.stop.signal, on: (p) => this.step(p.phase, p.done, p.total) };
  }

  private async lost<R>(e: unknown): Promise<R | null> {
    if (!(e instanceof VcolError && e.code === CODE.LOST) || e.sure || !(await this.link.again())) throw e;
    // the service may need a moment to see that the old connection is gone
    for (let k = 0; k < 20; k++) {
      const mine = (await this.link.jobs().catch(() => [])).find((x) => noteOf(x.note)?.id === this.note.id);
      if (mine && !mine.heard) return this.follow<R>(mine.job);
      if (!mine && this.link.ready()) break;
      await pause(250);
    }
    throw e;
  }
}

/** The service keeps at most 4096 bytes of it. */
function noteText(n: JobNote): string {
  const fits = (s: string): boolean => new TextEncoder().encode(s).length <= 4096;
  const all = JSON.stringify(n);
  if (fits(all) || n.again === undefined) return all;
  const { again: _, ...rest } = n;
  return JSON.stringify(rest);
}

const pause = (ms: number): Promise<void> => new Promise((ok) => setTimeout(ok, ms));

function noteOf(text: string): JobNote | null {
  try {
    const n = JSON.parse(text) as JobNote | null;
    return n && typeof n.id === 'string' && typeof n.kind === 'string' && typeof n.name === 'string' && typeof n.nothing === 'string' && typeof n.path === 'string' ? n : null;
  } catch {
    return null; // work without a name, such as a check, or of another version
  }
}

@Injectable({ providedIn: 'root' })
export class Jobs {
  private readonly link = inject(Connection);
  readonly all = signal<readonly Job[]>([]);
  readonly going = computed(() => this.all().filter((j) => !j.over()));
  /** The last one first. */
  readonly finished = computed(() => this.all().filter((j) => j.over()).reverse());
  private last = 0;

  /** For the end of the status bar. */
  readonly words = computed(() => {
    const waiting = this.going().filter((j) => j.state() === 'waiting').length;
    const running = this.going().length - waiting;
    if (running || waiting) return [running ? `${plural(running, 'job')} running` : '', waiting ? `${waiting} waiting` : ''].filter(Boolean).join(', ');
    const failed = this.finished().filter((j) => j.state() === 'failed' && !j.seen()).length;
    return failed ? `${plural(failed, 'job')} failed` : this.finished().length ? `${plural(this.finished().length, 'job')} finished` : '';
  });

  /** Closing the page would end them: their file is still on its way. */
  readonly bound = computed(() => this.going().some((j) => !j.handed()));
  readonly kinds = new Map<string, JobKind>();

  constructor() {
    effect(() => {
      if (this.link.epoch()) untracked(() => void this.adopt());
    });
  }

  of(f: OpenFile): readonly Job[] {
    return this.going().filter((j) => j.note.folder === f.folder && j.note.path === f.path);
  }

  /** The promise never fails: what became of it stands in the job. */
  start(file: OpenFile, plan: JobPlan): { readonly job: Job; readonly end: Promise<Job> } {
    const { work, ...note } = plan;
    const job = this.add({ ...note, id: crypto.randomUUID(), folder: file.folder, path: file.path });
    return { job, end: this.run(job, () => work(job)) };
  }

  private add(note: JobNote): Job {
    const job = new Job(++this.last, note, this.link);
    this.all.update((all) => [...all, job]);
    return job;
  }

  /** Work of a page that was closed or loaded again. */
  async adopt(): Promise<void> {
    const epoch = this.link.epoch();
    // of the page that was here a moment ago the service may not know yet that it is gone
    for (let k = 0; k < 12 && this.link.epoch() === epoch; k++) {
      const left = await this.link.jobs().catch(() => []);
      for (const x of left) {
        const note = noteOf(x.note);
        if (x.heard || (note && this.all().some((j) => j.note.id === note.id))) continue; // its own waits for it itself
        if (!note) {
          this.link.follow(x.job).catch(() => undefined); // nobody asks for the end of it any more
          continue;
        }
        const job = this.add(note);
        void this.run(job, () => job.follow(x.job));
      }
      if (!left.some((x) => x.heard)) return;
      await pause(250);
    }
  }

  private async run(job: Job, work: () => Promise<unknown>): Promise<Job> {
    const kind = (): JobKind | undefined => this.kinds.get(job.note.kind);
    try {
      const answer = await work();
      job.said.set(kind()?.said(job.note, answer) ?? '');
      job.state.set('done');
      kind()?.done?.(job);
    } catch (e) {
      const error = e instanceof VcolError ? e : new VcolError(0, messageOf(e));
      job.error.set(error);
      job.faults.set(error.faults);
      const phase = job.phase();
      if (error.code === CODE.STOPPED) {
        const at = job.done() ? ` at ${inBytes(phase) ? size(job.done()) : plural(job.done(), 'row')}` : '';
        job.said.set(`stopped by you${at}. ${job.note.nothing}`);
        job.state.set('stopped');
      } else {
        job.said.set(error.code === CODE.LOST ? `The connection was lost. ${job.handed() && !error.sure ? 'Look whether it was finished before that.' : job.note.nothing}` : `${reason(error)}. ${job.note.nothing}`);
        job.state.set('failed');
      }
    }
    return job;
  }

  clear(): void {
    this.all.set(this.going());
  }
}

/** Whether it is over within a moment: then no other page has to be shown for it. */
export const soon = (end: Promise<unknown>, ms = 600): Promise<boolean> => Promise.race([end.then(() => true), new Promise<boolean>((ok) => setTimeout(() => ok(false), ms))]);
