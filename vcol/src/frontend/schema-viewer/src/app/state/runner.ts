import { computed, signal } from '@angular/core';
import type { Place, ProgramKind } from '../data/code';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';
import { DO } from '../wire/messages';
import type { Files, OpenFile } from './files';

export type JsonValue = null | boolean | number | string | readonly JsonValue[] | { readonly [name: string]: JsonValue };

export interface RunCommand extends Place {
  readonly kind: string;
  readonly state: 'waiting' | 'running' | 'ok' | 'error' | 'done' | 'always';
  readonly ms: number;
  readonly changed?: number;
  readonly columns?: readonly string[];
  readonly rows?: readonly (readonly JsonValue[])[];
  readonly count?: number;
  readonly notice?: string | null;
  readonly error?: string;
  readonly goes?: string;
  readonly stays?: boolean;
}

export interface Call {
  readonly kind: ProgramKind;
  readonly name: string;
  readonly line: number;
  readonly column: number;
  readonly values: Readonly<Record<string, JsonValue>>;
}

export interface RunState {
  readonly run: string;
  readonly seq: number;
  readonly state: 'running' | 'paused' | 'done';
  readonly reason: 'step' | 'breakpoint' | 'pause' | 'time' | 'stopped' | 'error' | 'end' | null;
  readonly pausing: boolean;
  /** Seconds that a pause still has. */
  readonly left: number;
  readonly at: number;
  readonly trial: boolean;
  readonly commands: readonly RunCommand[];
  /** The innermost first. */
  readonly calls: readonly Call[];
  /** Why it could not run at all. */
  readonly error?: string;
  readonly not_done: readonly { readonly what: string; readonly name?: string; readonly table?: string; readonly times?: number }[];
}

export interface Break {
  readonly line: number;
  readonly kind?: string;
  readonly name?: string;
}

export interface Start {
  /** What stands in the list of runs. */
  readonly title: string;
  readonly text: string;
  readonly database: string;
  readonly trial: boolean;
  /** Stand still before the first command. */
  readonly pause: boolean;
  readonly breaks: readonly Break[];
  readonly rows?: number;
  /** The commands of the .qvcol with these numbers, for real: the engine marks each as done in the same moment. `text` is then only for showing them. */
  readonly stored?: { readonly name: string; readonly revision: number; readonly commands: readonly number[] };
  /** The text of the tab as it was then: the lines of the run are lines of it. */
  readonly of?: string;
}

/** A step of a program that was seen while the run stood still. */
export interface Trace {
  readonly program: string;
  readonly line: number;
  /** What was different when the next one came. */
  readonly said: string;
}

export interface Finished {
  readonly at: number;
  readonly title: string;
  readonly trial: boolean;
  readonly ms: number;
  readonly said: string;
  readonly bad: boolean;
}

export type StepWord = 'go' | 'into' | 'over' | 'out';

const pause = (ms: number): Promise<void> => new Promise((ok) => setTimeout(ok, ms));
export const jsonText = (v: JsonValue): string => (typeof v === 'string' ? v : JSON.stringify(v));

/**
 * One run that is looked at from outside (`vdb_code_step`). It lives in the service, with a thread of its own, so nothing here has to wait
 * for it: the page asks how it stands, often at first and then less often.
 */
export class Runner {
  readonly now = signal<RunState | null>(null);
  readonly start = signal<Start | null>(null);
  readonly file = signal<OpenFile | null>(null);
  readonly problem = signal<string | null>(null);
  readonly trace = signal<readonly Trace[]>([]);
  /** Until when the pause lasts. */
  readonly until = signal(0);
  readonly starting = signal(false);
  readonly going = computed(() => this.starting() || (!!this.now() && this.now()!.state !== 'done'));
  readonly paused = computed(() => (this.now()?.state === 'paused' ? this.now() : null));
  readonly history = signal<readonly Finished[]>([]);

  private round = 0;
  private began = 0;

  constructor(
    private readonly link: Connection,
    private readonly files: Files,
  ) {}

  async begin(file: OpenFile, s: Start): Promise<void> {
    if (this.going()) return;
    const round = ++this.round;
    this.now.set(null);
    this.trace.set([]);
    this.problem.set(null);
    this.start.set(s);
    this.file.set(file);
    this.starting.set(true);
    this.began = Date.now();
    try {
      const what = s.stored ? { name: s.stored.name, revision: s.stored.revision, commands: s.stored.commands } : { text: s.text };
      const ask = { do: 'start', ...what, trial: s.trial, pause: s.pause, breaks: s.breaks, rows: s.rows ?? 100, ...(s.database ? { database: s.database } : {}) };
      // on the thread that changes: the run opens the file as that one has it open
      const first = await this.files.change(file, '', () => this.link.do<RunState>(file.no(), DO.CODE_STEP, JSON.stringify(ask), { change: true }));
      if (round !== this.round || !first) return;
      this.take(first);
      void this.follow(round);
    } catch (e) {
      if (round !== this.round) return;
      this.problem.set(messageOf(e));
      this.finish(messageOf(e), true);
    } finally {
      if (round === this.round) this.starting.set(false);
    }
  }

  /** Until the run is over, or another one has taken its place. */
  async ended(): Promise<RunState | null> {
    const round = this.round;
    while (round === this.round && this.going()) await pause(20);
    return round === this.round ? this.now() : null;
  }

  step(word: StepWord, until?: { readonly line: number; readonly kind?: string; readonly name?: string }): Promise<void> {
    return this.say(until ? { do: word, until } : { do: word });
  }

  hold(): Promise<void> {
    return this.say({ do: 'pause' });
  }

  more(): Promise<void> {
    return this.say({ do: 'more' });
  }

  stop(): Promise<void> {
    return this.say({ do: 'stop' });
  }

  breaks(all: readonly Break[]): Promise<void> {
    return this.going() ? this.say({ do: 'breaks', breaks: all }) : Promise.resolve();
  }

  /** Its file was closed. What runs in the service ends there by itself. */
  forget(): void {
    this.round++;
    this.starting.set(false);
    for (const s of [this.now, this.start, this.problem, this.file]) s.set(null);
    this.trace.set([]);
  }

  /** Forgets the run and all that it said. */
  async reset(): Promise<void> {
    if (this.going()) await this.stop();
    this.round++;
    this.starting.set(false);
    const s = this.now();
    const no = this.file()?.no();
    if (s && no) this.link.do(no, DO.CODE_STEP, JSON.stringify({ do: 'end', run: s.run })).catch(() => undefined);
    this.now.set(null);
    this.start.set(null);
    this.problem.set(null);
    this.trace.set([]);
  }

  /** A run that was over when its answer came: the commands of the file. */
  shown(file: OpenFile, start: Start, s: RunState, began: number, bad: string | null): void {
    this.round++;
    this.file.set(file);
    this.start.set(start);
    this.problem.set(null);
    this.trace.set([]);
    this.began = began;
    this.now.set(s);
    const ran = s.commands.filter((c) => c.state === 'ok').length;
    this.finish(bad ?? `${ran} of ${s.commands.length} commands ran`, !!bad);
  }

  private async say(ask: object): Promise<void> {
    const s = this.now();
    const no = this.file()?.no();
    if (!s || !no || s.state === 'done') return;
    const round = this.round;
    try {
      const said = await this.link.do<RunState>(no, DO.CODE_STEP, JSON.stringify({ ...ask, run: s.run, seq: s.seq }));
      if (said && round === this.round) this.take(said);
    } catch (e) {
      // it may have ended or gone on meanwhile: the next look says how it stands
      if (round === this.round && !(e instanceof VcolError && (e.quiet || e.code === -1))) this.problem.set(messageOf(e));
    }
  }

  private async follow(round: number): Promise<void> {
    let wait = 15;
    while (round === this.round && this.now() && this.now()!.state !== 'done') {
      await pause(this.now()!.state === 'paused' ? 700 : wait);
      wait = Math.min(250, wait * 1.5);
      const s = this.now();
      if (round !== this.round || !s || s.state === 'done') break;
      const no = this.file()?.no();
      if (!no) continue; // the run goes on without a connection; it is found again by its number
      try {
        const said = await this.link.do<RunState>(no, DO.CODE_STEP, JSON.stringify({ do: 'look', run: s.run, seq: s.seq }));
        if (round !== this.round) return;
        if (said) {
          if (said.seq !== s.seq) wait = 15;
          this.take(said);
        }
      } catch (e) {
        if (round !== this.round) return;
        if (e instanceof VcolError && e.quiet) continue;
        const why = e instanceof VcolError && e.code === CODE.NOTFOUND ? 'This run is not known any more. Look at the data to see what it did.' : messageOf(e);
        this.problem.set(why);
        this.now.set({ ...s, state: 'done', reason: 'error' });
        this.finish(why, true);
      }
    }
  }

  private take(s: RunState): void {
    const was = this.now();
    if (was && was.run === s.run && s.seq < was.seq) return; // two answers have passed each other
    if (was?.state === 'done') return;
    // what a command gave comes only once
    const commands = s.commands.map((c, k) => {
      const old = was?.commands[k];
      return c.columns || c.error !== undefined || !old || (!old.columns && old.error === undefined) ? c : { ...old, state: c.state, ms: c.ms };
    });
    this.note(was, s);
    this.now.set({ ...s, commands });
    if (s.state === 'paused') this.until.set(Date.now() + s.left * 1000);
    if (s.state === 'done') {
      const bad = commands.find((c) => c.state === 'error');
      const ran = commands.filter((c) => c.state === 'ok').length;
      if (s.error) this.problem.set(s.error);
      this.finish(bad?.error ?? s.error ?? (s.reason === 'end' ? `${ran} of ${commands.length} commands ran` : s.reason === 'time' ? 'stopped after 60 seconds of standing still' : 'stopped'), !!bad || !!s.error);
    }
  }

  private finish(said: string, bad: boolean): void {
    const s = this.start();
    if (s) this.history.update((all) => [{ at: this.began, title: s.title, trial: s.trial, ms: Date.now() - this.began, said, bad }, ...all].slice(0, 100));
  }

  /** While it is gone through step by step, each place stays in a list with what it did. */
  private note(was: RunState | null, s: RunState): void {
    if (s.state === 'done') return;
    const before = was?.state === 'paused' ? was.calls[0] : undefined;
    const now = s.state === 'paused' ? s.calls[0] : undefined;
    if (before && now && this.trace().length) {
      const said = before.name === now.name ? changes(before.values, now.values) : '';
      if (before.line !== now.line || before.name !== now.name || said) this.trace.update((all) => all.map((t, k) => (k === all.length - 1 ? { ...t, said } : t)));
    }
    if (now && (!was || was.seq !== s.seq)) {
      const last = this.trace().at(-1);
      if (!before || before.line !== now.line || before.name !== now.name || !last) this.trace.update((all) => [...all, { program: now.name, line: now.line, said: '' }].slice(-1000));
    }
  }
}

function changes(was: Call['values'], now: Call['values']): string {
  const out: string[] = [];
  for (const [name, v] of Object.entries(now)) {
    const old = was[name];
    if (JSON.stringify(old) === JSON.stringify(v)) continue;
    if (v && old && typeof v === 'object' && typeof old === 'object' && !Array.isArray(v)) {
      const a = old as Readonly<Record<string, JsonValue>>;
      for (const [field, x] of Object.entries(v as Readonly<Record<string, JsonValue>>)) if (JSON.stringify(a[field]) !== JSON.stringify(x)) out.push(`${name}.${field} is ${jsonText(x)}`);
    } else out.push(`${name} is ${jsonText(v)}`);
  }
  return out.join(', ');
}
