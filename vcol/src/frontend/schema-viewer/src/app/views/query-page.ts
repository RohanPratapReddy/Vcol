import { Component, computed, inject, input, signal, viewChild } from '@angular/core';
import type { Effect } from '../data/effects';
import { count, plural, whole } from '../data/format';
import { Editor } from '../editor/editor';
import { ResultGrid, SentRows, TriedRows } from '../grid/result-grid';
import type { CodeTab } from '../state/code-tab';
import { Exports } from '../state/exports';
import { actionOf } from '../state/keys';
import { Prefs } from '../state/prefs';
import { Queries } from '../state/queries';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Menu, MenuItem } from '../ui/menu';
import { didWords, endWords, msWords } from './results-pane';

const COPY = 10_000;

/** A query: its text, and below it what it gave. As a tab of its own, or in the panel below a table. */
@Component({
  selector: 'v-query-page',
  imports: [Editor, Icon, Menu, ResultGrid],
  host: { class: 'query-page', '(keydown)': 'key($event)' },
  template: `
    <div class="query-bar">
      <button type="button" class="button main" [title]="'Run (' + prefs.key('next') + ')'" [disabled]="q().busy() || !tab().text().trim()" (click)="queries.run(q())">Run</button>
      <button type="button" class="button" [title]="'Run marked (' + prefs.key('marked') + ')'" [disabled]="q().busy() || !marked()" (click)="queries.run(q(), { marked: true })">Run marked</button>
      <button type="button" class="button" title="Run it, show what would change, and undo everything" [disabled]="q().busy() || !tab().text().trim()" (click)="queries.run(q(), { trial: true })">Try</button>
      @if (q().runner.going() || q().second.going()) {
        <button type="button" class="button" (click)="queries.stop(q())">Stop</button>
      }
      <label class="switch" [title]="q().canLive() ? 'Shows every change of the file' : 'Only for queries that read, once they were run'"><input type="checkbox" role="switch" [checked]="q().live()" [disabled]="!q().canLive()" (change)="queries.setLive(q(), !q().live())" /><span></span>Live</label>
      <select #db class="field" aria-label="Database" (change)="tab().database.set(db.value)">
        @for (d of databases(); track d) {
          <option [value]="d" [selected]="d === tab().database()">{{ tab().file.name }}, {{ d }}</option>
        }
      </select>
      <span class="anchor">
        <button type="button" class="field recent" aria-haspopup="menu" [attr.aria-expanded]="old()" [disabled]="!queries.recent().length" (click)="old.set(!old())">Recent<v-icon name="fold" /></button>
        @if (old()) {
          <v-menu [items]="recent()" (closed)="old.set(false)" />
        }
      </span>
      @if (docked()) {
        <button type="button" class="link" (click)="queries.undock(tab())">Open as tab</button>
      } @else {
        <span class="query-note">Temporary. The text of a query is never stored.</span>
      }
    </div>
    <div class="query-text"><v-editor [tab]="tab()" [label]="'Text of ' + tab().name()" /></div>

    @if (q().problem(); as p) {
      <p class="query-said bad-text" role="alert">{{ p }}</p>
    }
    @if (q().shows()) {
      <div class="page-tabs">
        <div class="tabs" role="tablist" aria-label="What the query gave">
        @for (p of pages(); track p.name) {
          <button type="button" role="tab" [attr.aria-selected]="q().page() === p.name" [class.chosen]="q().page() === p.name" (click)="turn(p.name)">{{ p.word }}</button>
        }
        </div>
        <span class="query-count" role="status">{{ said() }}</span>
      </div>
      @switch (q().page()) {
        @case ('messages') {
          <ul class="results-list">
            @for (m of messages(); track $index) {
              <li>{{ m }}</li>
            } @empty {
              <li class="mid">No messages.</li>
            }
          </ul>
        }
        @case ('plan') {
          @if (q().plan(); as plan) {
            @if (plan.problem(); as p) {
              <p class="query-said bad-text">{{ p }}</p>
            } @else {
              <v-result-grid [rows]="plan" label="Plan" />
            }
          }
        }
        @default {
          @if (source(); as s) {
            @if (wrong(); as p) {
              <p class="query-said bad-text" role="alert">{{ p }}</p>
            } @else if (s.total() === 0) {
              <p class="query-said">No rows.</p>
            } @else {
              @if (effect(); as e) {
                <p class="query-said">{{ effectWords(e) }}</p>
              }
              <v-result-grid [rows]="s" [live]="q().live()" />
            }
          } @else if (command(); as c) {
            @if (c.state === 'error') {
              <p class="query-said bad-text" role="alert">Line {{ c.line }}: {{ c.error }}</p>
            } @else {
              <p class="query-said">{{ trialWords(c) }}</p>
            }
          }
        }
      }
      @if (end(); as e) {
        <p class="query-said" [class.warn-text]="e.startsWith('BEGIN')">{{ e }}</p>
      }
      <div class="rows-foot">
        <span>{{ range() }}</span>
        <span class="mid">{{ copied() }}</span>
        <button type="button" class="button" [disabled]="!source()?.total()" (click)="copy()">Copy result</button>
        <button type="button" class="button" [disabled]="!outgoing()" [title]="outgoing() ? '' : 'Only the result of a command that reads can be exported'" (click)="exports.open(outgoing()!, tab().database())">Export result</button>
      </div>
    } @else if (!q().problem()) {
      <p class="query-said mid">{{ q().busy() ? 'Running' : 'Nothing was run yet. Closing the tab throws the query and its results away. The data stay.' }}</p>
    }
  `,
})
export class QueryPage {
  readonly tab = input.required<CodeTab>();
  readonly docked = input(false);
  protected readonly work = inject(Workspace);
  protected readonly queries = inject(Queries);
  protected readonly exports = inject(Exports);
  protected readonly prefs = inject(Prefs);
  protected readonly old = signal(false);
  protected readonly copied = signal('');
  private readonly grid = viewChild(ResultGrid);
  protected readonly q = computed(() => this.queries.of(this.tab()));
  protected readonly databases = computed(() => (this.tab().file.databases() ?? []).map((d) => d.name));
  protected readonly marked = computed(() => {
    const [a, b] = this.tab().caret();
    return this.tab().text().slice(a, b).trim() !== '';
  });
  protected readonly recent = computed<readonly MenuItem[]>(() => this.queries.recent().map((text) => ({ label: text.replace(/\s+/g, ' ').slice(0, 80), run: () => this.tab().write(text) })));

  protected readonly pages = computed(() => {
    const q = this.q();
    const out: { name: number | 'messages' | 'plan'; word: string }[] = Array.from({ length: q.count() }, (_, k) => ({ name: k, word: `Result ${k + 1}` }));
    out.push({ name: 'messages', word: `Messages ${this.messages().length}` });
    if (q.shows() === 'readings') out.push({ name: 'plan', word: 'Plan' });
    return out;
  });

  protected readonly messages = computed(() => {
    const q = this.q();
    const out = q.messages().map((m) => `Line ${m.line}: ${m.text}`);
    if (q.runner.problem() && q.shows() === 'run') out.push(q.runner.problem()!);
    return out;
  });

  protected readonly reading = computed(() => {
    const p = this.q().page();
    return typeof p === 'number' && this.q().shows() === 'readings' ? (this.q().readings()[p] ?? null) : null;
  });
  /** The command whose result can go to a file. */
  protected readonly outgoing = computed(() => {
    const sql = this.reading()?.sql;
    return sql && !this.wrong() && !/^\s*(explain|show|describe|desc)\b/i.test(sql) ? sql : null;
  });
  protected readonly command = computed(() => {
    const p = this.q().page();
    return typeof p === 'number' && this.q().shows() === 'run' ? (this.q().commands()[p] ?? null) : null;
  });
  protected readonly effect = computed(() => {
    const p = this.q().page();
    return typeof p === 'number' && this.q().shows() === 'run' ? (this.q().effects()[p] ?? null) : null;
  });
  private readonly sent = computed(() => {
    const c = this.command();
    const e = this.effect();
    if (e) return new TriedRows(e);
    if (c && this.q().runner.start()?.trial && /^(insert|update|delete|replace)/.test(c.kind) && !/\breturning\b/i.test(this.q().tab.text())) return null; // its rows are still being compared
    return c?.columns?.length ? new SentRows(c.columns, c.rows ?? []) : null;
  });
  protected readonly source = computed(() => this.reading()?.rows ?? this.sent());
  protected readonly wrong = computed(() => this.reading()?.rows.problem() ?? null);

  protected readonly trialWords = (c: NonNullable<ReturnType<typeof this.command>>): string => {
    if (c.state !== 'ok') return c.state;
    const n = c.changed ?? 0;
    return this.q().runner.start()?.trial && n ? `Trial: ${plural(n, 'row')} would change. Nothing is changed yet.` : didWords(c);
  };

  protected readonly effectWords = (e: Effect): string => {
    const n = (what: string): number => e.rows.filter((r) => r.what === what).length;
    const same = n('same');
    const noOld = e.rows.some((r) => r.what === 'changed' && !r.was);
    const word = n('deleted') ? 'be deleted' : n('added') === e.rows.length ? 'be added' : n('added') ? 'be added or changed' : 'change';
    return `Trial: ${plural(e.all, 'row')} would ${word}. Nothing is changed yet.${e.all > e.rows.length ? ` The first ${count(e.rows.length)} are shown.` : ''}${same ? ` ${plural(same, 'row')} of them would get the values that ${same === 1 ? 'it has' : 'they have'} already.` : ''}${noOld ? ' Where no old value stands, the row cannot be found by its key.' : ''}`;
  };

  protected readonly said = computed(() => {
    const q = this.q();
    if (q.live()) return q.paused() ? 'live, paused' : `live${q.changed() ? `, changed ${new Date(q.changed()!).toTimeString().slice(0, 8)}` : ''}`;
    const r = this.reading()?.rows;
    if (r) return r.total() === null ? '' : `${plural(r.total()!, 'row')}${r.ms() === null ? '' : `, ${msWords(r.ms()!)}`}`;
    const c = this.command();
    return c?.state === 'ok' ? `${didWords(c)}, ${msWords(c.ms)}` : '';
  });

  protected readonly end = computed(() => {
    const q = this.q();
    if (q.shows() !== 'run' || !q.runner.now()) return '';
    return endWords(q.commands(), q.runner.start()?.trial ?? false, q.runner.now()!.state === 'done');
  });

  protected readonly range = computed(() => {
    const n = this.source()?.total();
    const g = this.grid();
    if (!n || !g) return '';
    const [a, b] = g.range();
    const all = this.effect()?.all ?? this.command()?.count ?? n;
    return `Rows ${count(Math.min(a + 1, n))} to ${count(Math.min(b, n))} of ${count(all)}${all > n ? `, the first ${count(n)} are here` : ''}`;
  });

  protected turn(p: number | 'messages' | 'plan'): void {
    if (p === 'plan') this.queries.plan(this.q());
    else this.q().page.set(p);
  }

  /** As lines with tabs between the values: every table program takes that. */
  protected async copy(): Promise<void> {
    const s = this.source();
    if (!s) return;
    const safe = (text: string): string => (/["\t\r\n]/.test(text) ? `"${text.replaceAll('"', '""')}"` : text);
    const names = s.columns().map((c) => safe(c.name));
    const lines: string[] = [names.join('\t')];
    try {
      const r = this.reading()?.rows;
      if (r) {
        const got = await r.firstRows(COPY, new AbortController().signal);
        for (const [k, row] of got.rows.entries()) lines.push(row.map((v, c) => safe(whole(v, got.types[k]![c]!))).join('\t'));
      } else for (let k = 0; k < (s.total() ?? 0); k++) lines.push(names.map((_, c) => safe(whole(s.cell(k, c) ?? null, s.typeAt(k, c)))).join('\t'));
      await navigator.clipboard.writeText(lines.join('\n'));
      this.copied.set(`${plural(lines.length - 1, 'row')} copied${(s.total() ?? 0) > lines.length - 1 ? `, the first of ${count(s.total()!)}` : ''}`);
    } catch {
      this.copied.set('The result could not be copied.');
    }
    setTimeout(() => this.copied.set(''), 4000);
  }

  protected key(e: KeyboardEvent): void {
    const id = actionOf(this.prefs.keys(), e, 'code');
    if (id === 'next') void this.queries.run(this.q());
    else if (id === 'marked') void this.queries.run(this.q(), { marked: true });
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}

/** The queries below a table. */
@Component({
  selector: 'v-query-dock',
  imports: [Icon, QueryPage],
  host: { class: 'query-dock' },
  template: `
    <div class="page-tabs">
      <span class="unseen" role="tablist" aria-label="Queries" [attr.aria-owns]="owns()"></span>
      @for (t of queries.docked(); track t.id) {
        <span class="dock-tab" [class.chosen]="t === queries.at()"><button type="button" role="tab" [id]="'dock-' + $index" [attr.aria-selected]="t === queries.at()" (click)="queries.at.set(t)">{{ t.name() }}</button><button type="button" class="plain small" title="Close" [attr.aria-label]="'Close ' + t.name()" (click)="queries.close(t)"><v-icon name="close" /></button></span>
      }
      @if (work.tab(); as t) {
        <button type="button" class="plain small" title="New query" aria-label="New query" (click)="queries.dock(t.file)"><v-icon name="plus" /></button>
      }
    </div>
    @if (queries.at(); as t) {
      <v-query-page [tab]="t" [docked]="true" />
    }
  `,
})
export class QueryDock {
  protected readonly queries = inject(Queries);
  protected readonly work = inject(Workspace);
  protected readonly owns = (): string => this.queries.docked().map((_, k) => `dock-${k}`).join(' ');
}

/** At the right of a query: everything that is live now. */
@Component({
  selector: 'v-live-list',
  host: { class: 'details live-list', role: 'complementary', 'aria-label': 'Live queries' },
  template: `
    <div class="value-head"><h2>Live queries</h2><button type="button" class="link" (click)="all()">{{ some() ? 'Pause all' : 'Go on' }}</button></div>
    <div class="details-body">
      @for (q of queries.liveOnes(); track q.tab.id) {
        <div class="live-one">
          <b>{{ q.tab.name() }}</b><span class="mid">{{ q.paused() ? 'paused' : 'live' }}</span>
          <p class="code">{{ first(q.tab.text()) }}</p>
          <button type="button" class="link" (click)="queries.setPaused(q, !q.paused())">{{ q.paused() ? 'Go on' : 'Pause' }}</button>
          <button type="button" class="link" (click)="queries.setLive(q, false)">Switch off</button>
        </div>
      }
    </div>
  `,
})
export class LiveList {
  protected readonly queries = inject(Queries);
  protected readonly some = computed(() => this.queries.liveOnes().some((q) => !q.paused()));
  protected readonly first = (s: string): string => s.trim().replace(/\s+/g, ' ').slice(0, 90);

  protected all(): void {
    const pause = this.some();
    for (const q of this.queries.liveOnes()) this.queries.setPaused(q, pause);
  }
}
