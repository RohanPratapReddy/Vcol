import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { Look, spanOf, lineStarts } from '../data/code';
import { Effect, Part, SHOWN, before, effectOf, own, targetOf, usedBy, withRows } from '../data/effects';
import { plural } from '../data/format';
import { RowSource } from '../data/rows';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { DO } from '../wire/messages';
import { Code } from './code';
import { CodeTab } from './code-tab';
import type { OpenFile } from './files';
import { RunCommand, Runner } from './runner';
import { Workspace } from './workspace';

/** One command of a query that was only read: its rows are asked for as somebody looks at them. */
export interface Reading {
  readonly sql: string;
  readonly rows: RowSource;
}

const READS = /^(select|show|explain|describe|desc|values)\b/;
const CHANGES = /\b(insert|update|delete|merge|replace)\b/i;
/** Between two answers of a live query. */
const REST = 500;

/** What a query tab has asked and got. It is only in the memory of the page: closing the tab forgets it. */
export class Query {
  readonly readings = signal<readonly Reading[]>([]);
  readonly runner: Runner;
  /** Looks, in a second test run, how the rows were before each command. */
  readonly second: Runner;
  /** Of a query that was tried: the rows of each command, before and after. */
  readonly effects = signal<readonly (Effect | null)[]>([]);
  /** Which of the two is shown; null: nothing was run yet. */
  readonly shows = signal<'readings' | 'run' | null>(null);
  readonly page = signal<number | 'messages' | 'plan'>(0);
  readonly problem = signal<string | null>(null);
  readonly asking = signal(false);
  readonly live = signal(false);
  readonly paused = signal(false);
  readonly changed = signal<number | null>(null);
  readonly plan = signal<RowSource | null>(null);
  last = 0;
  timer = 0;

  constructor(
    readonly tab: CodeTab,
    link: Connection,
    files: Workspace['files'],
  ) {
    this.runner = new Runner(link, files);
    this.second = new Runner(link, files);
  }

  readonly commands = computed<readonly RunCommand[]>(() => (this.shows() === 'run' ? (this.runner.now()?.commands ?? []) : []));
  readonly count = computed(() => (this.shows() === 'readings' ? this.readings().length : this.commands().filter((c) => c.state !== 'waiting').length));
  readonly messages = computed(() => this.commands().flatMap((c) => (c.notice ? [{ line: c.line, text: c.notice }] : [])));
  readonly busy = computed(() => this.asking() || this.runner.going() || this.second.going());
  /** Only reading can be live. */
  readonly canLive = computed(() => this.shows() === 'readings' && this.readings().length > 0);

  forget(): void {
    for (const r of this.readings()) r.rows.end();
    this.plan()?.end();
    this.plan.set(null);
    this.readings.set([]);
  }
}

/** Queries that nobody stores (ui-ideas.md, "Queries that are not stored"). */
@Injectable({ providedIn: 'root' })
export class Queries {
  private readonly link = inject(Connection);
  private readonly work = inject(Workspace);
  private readonly code = inject(Code);
  private readonly all = new Map<CodeTab, Query>();
  /** Those in the panel below a table. */
  readonly docked = signal<readonly CodeTab[]>([]);
  readonly at = signal<CodeTab | null>(null);
  readonly recent = signal<readonly string[]>([]);
  private readonly told = signal(0);

  readonly liveOnes = computed(() => {
    this.told();
    return [...this.all.values()].filter((q) => q.live());
  });

  constructor() {
    effect(() => {
      const open = this.work.files.open();
      untracked(() => {
        for (const t of this.docked()) if (!open.includes(t.file)) this.close(t);
      });
    });
    this.work.files.listen((f, changed) => {
      for (const q of this.all.values()) {
        if (q.tab.file !== f) continue;
        // after a lost connection the numbers of its results mean nothing any more
        if (!changed && q.shows() === 'readings' && !q.live()) for (const r of q.readings()) if (r.rows.lostBefore(f.no())) r.rows.set(f.no(), [], null);
        if (q.live() && !q.paused()) this.again(q);
      }
    });
    document.addEventListener('visibilitychange', () => {
      if (document.visibilityState === 'visible') for (const q of this.liveOnes()) if (!q.paused()) this.again(q);
    });
  }

  of(t: CodeTab): Query {
    let q = this.all.get(t);
    if (!q) {
      q = new Query(t, this.link, this.work.files);
      this.all.set(t, q);
      t.over = () => this.over(t);
      this.told.update((n) => n + 1);
    }
    return q;
  }

  open(file: OpenFile, text = ''): CodeTab {
    const t = this.code.newQuery(file, text);
    this.of(t);
    return t;
  }

  /** A query in the panel below the table. */
  dock(file: OpenFile): void {
    const t = this.code.newQuery(file, '', false);
    this.of(t);
    this.docked.update((all) => [...all, t]);
    this.at.set(t);
  }

  undock(t: CodeTab): void {
    this.docked.update((all) => all.filter((x) => x !== t));
    this.at.set(this.docked().at(-1) ?? null);
    this.work.add(t);
  }

  close(t: CodeTab): void {
    if (this.docked().includes(t)) {
      this.docked.update((all) => all.filter((x) => x !== t));
      this.at.set(this.docked().at(-1) ?? null);
      t.end();
    } else this.work.drop(t);
  }

  /** The tab is closed. */
  over(t: CodeTab): void {
    const q = this.all.get(t);
    if (!q) return;
    this.all.delete(t);
    clearTimeout(q.timer);
    q.live.set(false);
    q.forget();
    void q.runner.reset();
    void q.second.reset();
    this.told.update((n) => n + 1);
  }

  /** `marked`: only the text that is marked. `trial`: what changes is undone at the end. */
  async run(q: Query, o: { marked?: boolean; trial?: boolean } = {}): Promise<void> {
    if (q.busy()) return;
    const t = q.tab;
    const [a, b] = t.caret();
    const text = o.marked ? t.text().slice(a, b) : t.text();
    if (!text.trim()) return;
    q.asking.set(true);
    q.problem.set(null);
    this.setLive(q, false);
    try {
      const look = await this.work.files.within<Look>(t.file, t.database(), DO.CODE_LOOK, text);
      const wrong = look?.errors[0];
      if (wrong && !look.commands.length) throw new Error(`Line ${wrong.line}: ${wrong.message}`);
      this.recent.update((all) => [text, ...all.filter((x) => x !== text)].slice(0, 30));
      const starts = lineStarts(text);
      const parts = (look?.commands ?? []).map((c) => ({ kind: c.kind, sql: text.slice(...spanOf(text, starts, c)) }));
      q.forget();
      q.page.set(0);
      q.changed.set(null);
      q.effects.set([]);
      if (!o.trial && parts.length && parts.every((c) => READS.test(c.kind) || (c.kind === 'with' && !CHANGES.test(c.sql)))) {
        q.readings.set(parts.map((c) => ({ sql: c.sql, rows: new RowSource(this.link, { database: t.database(), table: '' }, true, c.sql) })));
        q.shows.set('readings');
        for (const r of q.readings()) {
          r.rows.set(t.file.no(), [], null);
          r.rows.want(0, 1);
        }
      } else {
        const go = async (trial: boolean): Promise<void> => {
          q.shows.set('run');
          this.work.asking.set(null);
          if (trial) await this.tryOut(q, text, parts);
          else await q.runner.begin(t.file, { title: t.name(), text, database: t.database(), trial, pause: false, breaks: [], rows: 1000 });
        };
        if (o.trial) await go(true);
        else {
          q.shows.set(null);
          this.work.asking.set({
            title: 'Run this for real?',
            text: `${plural(parts.length, 'command')}. What ${parts.length === 1 ? 'it changes' : 'they change'} in ${t.file.name} stays.`,
            sql: text.length > 400 ? `${text.slice(0, 400)}\n..` : text,
            yes: 'Run',
            run: () => {
              void go(false);
              return Promise.resolve(null);
            },
            other: { word: 'Try first', run: () => void go(true) },
          });
        }
      }
    } catch (e) {
      if (!(e instanceof VcolError && e.quiet)) q.problem.set(messageOf(e));
      else q.problem.set('No connection to the service.');
      q.shows.set(null);
    } finally {
      q.asking.set(false);
    }
  }

  /**
   * A test run with RETURNING behind each command that changes rows, so it says how they would be. Then a second one that asks for the same rows right before each command.
   * Nothing of either stays. When the first one fails for whatever reason, the text runs as it was written: its own answer is what counts.
   */
  private async tryOut(q: Query, text: string, parts: readonly Part[]): Promise<void> {
    const t = q.tab;
    const start = { title: t.name(), text, database: t.database(), trial: true, pause: false, breaks: [], rows: 1000 };
    let database = t.database();
    const targets = parts.map((p) => {
      database = usedBy(p) ?? database;
      const at = targetOf(p);
      const tables = at && t.file.contents().get(at.database ?? database)?.tables;
      const info = tables?.find((x) => x.name.toLowerCase() === at!.table.toLowerCase());
      return at && info ? { at: { ...at, table: info.name }, info } : null;
    });
    if (!targets.some(Boolean)) return q.runner.begin(t.file, start);
    await q.runner.begin(t.file, { ...start, text: parts.map((p, k) => (targets[k] ? withRows(p) : p.sql)).join(';\n') });
    const s = await q.runner.ended();
    if (!s || s.reason === 'stopped') return;
    if (s.reason !== 'end' || s.commands.length !== parts.length) return q.runner.begin(t.file, start);
    const now = s.commands.map((c, k) => (targets[k] && c.state === 'ok' && c.columns && c.rows ? own(targets[k]!.info, c.columns, c.rows) : null));
    const asks = parts.map((p, k) => (now[k] && !p.kind.startsWith('delete') ? before(targets[k]!.at, targets[k]!.info, now[k]!) : null));
    let was: readonly (RunCommand | undefined)[] = [];
    if (asks.some(Boolean)) {
      await q.second.begin(t.file, { ...start, rows: SHOWN, text: parts.flatMap((p, k) => (asks[k] ? [asks[k]!, p.sql] : [p.sql])).join(';\n') });
      const said = (await q.second.ended())?.commands ?? [];
      let at = 0;
      was = asks.map((a) => {
        const mine = a ? said[at++] : undefined;
        at++;
        return mine;
      });
    }
    q.effects.set(
      now.map((rows, k) => {
        if (!rows?.length) return null;
        const old = was[k]?.state === 'ok' ? (was[k]!.rows ?? null) : null;
        return effectOf(parts[k]!.kind, targets[k]!.info, rows, old, s.commands[k]!.count ?? rows.length);
      }),
    );
  }

  stop(q: Query): void {
    void q.runner.stop();
    void q.second.stop();
  }

  setLive(q: Query, on: boolean): void {
    q.live.set(on);
    q.paused.set(false);
    clearTimeout(q.timer);
    if (on) this.again(q);
  }

  setPaused(q: Query, on: boolean): void {
    q.paused.set(on);
    clearTimeout(q.timer);
    if (!on) this.again(q);
  }

  /** Runs it once more, but never before the last answer is here, and not while nobody can see it. */
  private again(q: Query): void {
    clearTimeout(q.timer);
    if (document.visibilityState !== 'visible') return;
    const wait = q.last + REST - Date.now();
    if (wait > 0 || q.readings().some((r) => r.rows.busy())) {
      q.timer = window.setTimeout(() => this.again(q), Math.max(50, wait));
      return;
    }
    if (!q.live() || q.paused()) return;
    q.last = Date.now();
    q.changed.set(q.last);
    for (const r of q.readings()) {
      r.rows.set(q.tab.file.no(), [], null);
      r.rows.want(0, 1);
    }
  }

  plan(q: Query): void {
    q.page.set('plan');
    const at = q.readings()[0];
    if (q.plan() || !at) return;
    const rows = new RowSource(this.link, { database: q.tab.database(), table: '' }, true, /^\s*(explain|show|describe|desc)\b/i.test(at.sql) ? at.sql : `EXPLAIN ${at.sql}`);
    rows.set(q.tab.file.no(), [], null);
    rows.want(0, 1);
    q.plan.set(rows);
  }

  readonly status = computed(() => {
    const t = this.work.area() === 'work' ? this.work.code() : null;
    if (!t || t.kind !== 'query') return null;
    this.told();
    const q = this.all.get(t);
    const live = this.liveOnes().length;
    if (live) return plural(live, 'live query', 'live queries');
    if (!q || q.shows() === null) return `${t.name()}: nothing was run yet`;
    if (q.busy()) return `${t.name()}: running`;
    if (q.shows() === 'run' && q.runner.start()?.trial) return `${t.name()}: trial, nothing changed`;
    return `${t.name()}: ${plural(q.count(), 'result')}`;
  });
}
