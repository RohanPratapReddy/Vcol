import { Injectable, computed, inject, signal } from '@angular/core';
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

export interface JobPlan {
  readonly name: string;
  /** Behind the numbers: "into orders", "to orders.csv". */
  readonly where?: string;
  /** Gives the words for the end. */
  readonly work: (job: Job) => Promise<string>;
  readonly after?: (job: Job) => JobAction | null;
  /** What is true when it was stopped or has failed. */
  readonly nothing: string;
}

const PHASES: Readonly<Record<Progress['phase'] | 'send', string>> = { send: 'sending', read: 'reading', add: 'adding', write: 'writing' };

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
  private began = 0;
  private readonly left = signal(0);

  constructor(
    readonly id: number,
    readonly file: OpenFile,
    readonly plan: JobPlan,
    private readonly link: Connection,
  ) {}

  /** 0 to 100, or null: nobody can tell. */
  readonly percent = computed(() => (this.done() && this.total() ? Math.floor((100 * this.done()) / this.total()) : null));

  readonly detail = computed(() => {
    if (this.stopping()) return 'stopping';
    const phase = this.phase();
    if (!phase) return 'waits until the work before it is done';
    const n = (k: number): string => (phase === 'send' ? size(k) : count(k));
    const rows = phase === 'send' ? '' : ' rows';
    const how = this.done() && this.total() ? `${n(this.done())} of ${n(this.total())}${rows}` : this.done() ? `${n(this.done())}${rows}` : this.total() ? `${n(this.total())}${rows}` : '';
    const left = this.left();
    return [this.plan.where, how ? `${PHASES[phase]} ${how}` : PHASES[phase], left > 1 ? `about ${left < 90 ? plural(left, 'second') : plural(Math.round(left / 60), 'minute')} left` : ''].filter(Boolean).join(', ');
  });

  step(phase: Progress['phase'] | 'send', done: number, total: number): void {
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

  /** One question of this job to the service. */
  ask<R>(what: WorkName, o: Omit<WorkOptions, 'stop' | 'on'> = {}): Promise<R | null> {
    return this.link.work<R>(this.file.no(), what, { ...o, stop: this.stop.signal, on: (p) => this.step(p.phase, p.done, p.total) });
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

  of(f: OpenFile): readonly Job[] {
    return this.going().filter((j) => j.file === f);
  }

  /** The promise never fails: what became of it stands in the job. */
  start(file: OpenFile, plan: JobPlan): { readonly job: Job; readonly end: Promise<Job> } {
    const job = new Job(++this.last, file, plan, this.link);
    this.all.update((all) => [...all, job]);
    return { job, end: this.run(job) };
  }

  private async run(job: Job): Promise<Job> {
    try {
      job.said.set(await job.plan.work(job));
      job.state.set('done');
    } catch (e) {
      const error = e instanceof VcolError ? e : new VcolError(0, messageOf(e));
      job.error.set(error);
      job.faults.set(error.faults);
      if (error.code === CODE.STOPPED) {
        const at = job.done() ? ` at ${job.phase() === 'send' ? size(job.done()) : plural(job.done(), 'row')}` : '';
        job.said.set(`stopped by you${at}. ${job.plan.nothing}`);
        job.state.set('stopped');
      } else {
        job.said.set(error.code === CODE.LOST ? 'The connection was lost. Look whether it was finished before that.' : `${reason(error)}. ${job.plan.nothing}`);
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
