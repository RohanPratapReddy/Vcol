import { Component, computed, inject, linkedSignal, signal } from '@angular/core';
import { plural, count, when } from '../data/format';
import { ResultGrid, SentRows } from '../grid/result-grid';
import { Code, qvcol } from '../state/code';
import { RunCommand } from '../state/runner';
import { Workspace } from '../state/workspace';
import { CodeLine } from '../ui/code-line';
import { Icon } from '../ui/icon';

type Name = 'results' | 'messages' | 'problems' | 'history';

export const msWords = (ms: number): string => (ms < 10 ? `${ms.toFixed(2)} ms` : ms < 1000 ? `${ms.toFixed(0)} ms` : `${(ms / 1000).toFixed(1)} s`);

/** What a command did, in a few words. */
export function didWords(c: RunCommand): string {
  if (c.columns?.length) return plural(c.count ?? c.rows?.length ?? 0, 'row');
  const n = c.changed ?? 0;
  if (/^insert/.test(c.kind)) return `${count(n)} added`;
  if (/^delete/.test(c.kind)) return `${count(n)} deleted`;
  if (/^(update|merge)/.test(c.kind)) return `${count(n)} changed`;
  const made = /^create (.*)/.exec(c.kind);
  if (made) return `new ${made[1]}`;
  return n ? `${count(n)} changed` : 'done';
}

/** How it ended, in one sentence. A BEGIN that nobody has ended is undone by the engine, and that must not be found out later. */
export function endWords(commands: readonly RunCommand[], trial: boolean, over: boolean): string {
  if (trial) return over ? `Test run: nothing was saved. Everything was undone.${commands.some((c) => c.state === 'ok' && /^(insert|update|merge|replace)/.test(c.kind)) ? ' Keys and rules are checked only in a real run.' : ''}` : 'Test run: nothing is saved. Everything is undone when the run ends.';
  const last = commands.filter((c) => c.state === 'ok' && /^(begin|start|commit|rollback|end)/.test(c.kind)).at(-1);
  if (over && last && /^(begin|start)/.test(last.kind)) return 'BEGIN without COMMIT: everything since then was undone.';
  return over ? '' : 'Real run: what is done stays.';
}

/** What a run gave, what is wrong in the texts, and what ran before. */
@Component({
  selector: 'v-results',
  imports: [CodeLine, Icon, ResultGrid],
  host: { class: 'results' },
  template: `
    <div class="page-tabs">
      <div class="tabs" role="tablist" aria-label="Results">
      @for (p of pages(); track p.name) {
        <button type="button" role="tab" [id]="'results-' + p.name" [attr.aria-selected]="page() === p.name" [tabindex]="page() === p.name ? 0 : -1" [class.chosen]="page() === p.name" (click)="page.set(p.name)" (keydown)="key($event)">{{ p.word }}</button>
      }
      </div>
      <button type="button" class="plain small" title="Close" aria-label="Close the results" (click)="work.resultsOpen.set(false)"><v-icon name="close" /></button>
    </div>
    <div class="results-body">
      @switch (page()) {
        @case ('results') {
          @if (opened(); as o) {
            <div class="results-head">
              <button type="button" class="button low" (click)="open.set(-1)">Back</button>
              <span>Command in line {{ o.line }}: {{ words(o) }}@if ((o.count ?? 0) > (o.rows?.length ?? 0)) {, the first {{ o.rows?.length }} are shown}</span>
            </div>
            <v-result-grid [rows]="rows()!" />
          } @else {
            @if (code.runner.problem(); as p) {
              <p class="bad-text" role="alert">{{ p }}</p>
            }
            @if (steps().length) {
              <table class="run-lines">
                <thead><tr><th>Line</th><th>Command</th><th>Result</th></tr></thead>
                <tbody>
                  @for (s of steps(); track $index) {
                    <tr><td class="code">{{ s.line }}</td><td><v-code [text]="s.text" /></td><td [class.warn-text]="s.wait">{{ s.said }}</td></tr>
                  }
                </tbody>
              </table>
            } @else if (lines().length) {
              <table class="run-lines">
                <thead><tr><th>Line</th><th>Command</th><th>Goes to</th><th>Rows</th><th>Time</th></tr></thead>
                <tbody>
                  @for (l of lines(); track $index) {
                    <tr>
                      <td class="code">{{ l.c.line }}</td>
                      <td><v-code [text]="l.text" /></td>
                      <td class="code-goes">{{ l.goes }}</td>
                      <td>
                        @if (l.c.columns?.length) {
                          <button type="button" class="link" (click)="open.set($index)">{{ l.said }}</button>
                        } @else {
                          <span [class.bad-text]="l.c.state === 'error'" [class.warn-text]="l.c.state === 'running'">{{ l.said }}</span>
                        }
                      </td>
                      <td class="code">{{ l.time }}</td>
                    </tr>
                  }
                </tbody>
              </table>
            } @else if (code.running()) {
              <p>The commands are running.</p>
            } @else if (!code.runner.problem()) {
              <p class="mid">Nothing was run yet.</p>
            }
            @if (end(); as e) {
              <p class="results-end">{{ e }}</p>
            }
          }
        }
        @case ('messages') {
          <ul class="results-list">
            @for (m of messages(); track $index) {
              <li>{{ m }}</li>
            } @empty {
              <li class="mid">No messages.</li>
            }
          </ul>
        }
        @case ('problems') {
          <ul class="results-list">
            @for (p of code.problems(); track $index) {
              <li><button type="button" class="link" (click)="work.show(p.tab); p.tab.jump.set(p.line)">{{ p.tab.name() }}, line {{ p.line }}</button> {{ p.text }}</li>
            } @empty {
              <li class="mid">No problems in the open texts.</li>
            }
          </ul>
        }
        @case ('history') {
          @if (code.runner.history().length) {
            <table class="run-lines">
              <thead><tr><th>When</th><th>What</th><th>Run</th><th>End</th><th>Time</th></tr></thead>
              <tbody>
                @for (h of code.runner.history(); track h) {
                  <tr><td>{{ time(h.at) }}</td><td>{{ h.title }}</td><td>{{ h.trial ? 'test' : 'real' }}</td><td [class.bad-text]="h.bad">{{ h.said }}</td><td class="code">{{ ms(h.ms) }}</td></tr>
                }
              </tbody>
            </table>
            <p class="results-end mid">This list is only in the memory of this page.</p>
          } @else {
            <p class="mid">Nothing was run yet.</p>
          }
        }
      }
    </div>
  `,
})
export class ResultsPane {
  protected readonly work = inject(Workspace);
  protected readonly code = inject(Code);
  protected readonly page = signal<Name>('results');
  protected readonly open = linkedSignal<unknown, number>({ source: this.code.runner.start, computation: () => -1 });
  protected readonly words = didWords;
  protected readonly time = when;
  protected readonly ms = msWords;

  protected readonly pages = computed<readonly { name: Name; word: string }[]>(() => [
    { name: 'results', word: 'Results' },
    { name: 'messages', word: `Messages ${this.messages().length}` },
    { name: 'problems', word: `Problems ${this.code.problems().length}` },
    { name: 'history', word: 'Run history' },
  ]);

  private readonly texts = computed(() => (this.code.runner.start()?.text ?? '').split('\n'));

  protected readonly lines = computed(() => {
    const s = this.code.runner.now();
    if (!s) return [];
    const file = this.code.runner.file();
    const at = s.state === 'paused' ? this.code.pausedAt(s) : -1;
    return s.commands.map((c, k) => {
      const first = [...(this.texts()[c.line - 1] ?? '')].slice(c.column - 1, c.column - 1 + Math.min(c.length, 160)).join('');
      const makes = c.goes === 'qvcol' || /^(create|drop|alter) (or replace )?(function|procedure|trigger|script)|^(grant|revoke)/.test(c.kind);
      const said =
        c.state === 'error' ? (c.error ?? 'failed')
        : c.state === 'ok' ? didWords(c)
        : c.state === 'done' ? 'done before'
        : k === at ? 'waiting for you'
        : c.state === 'running' ? 'running'
        : s.state === 'done' ? 'not run' : 'waiting';
      return { c, text: first, said, goes: c.columns?.length || c.stays ? 'only looks' : file ? (makes ? qvcol(file) : file.name) : '', time: c.state === 'ok' || c.state === 'error' ? msWords(c.ms) : '' };
    });
  });

  /** Inside a program its own steps count, not the command that called it. */
  protected readonly steps = computed(() => {
    const t = this.code.tab();
    const s = this.code.runner.now();
    if (!t || t.kind !== 'program' || t.programKind === 'script' || !s || s.state === 'done') return [];
    const trace = this.code.runner.trace();
    return trace.map((x, k) => {
      const last = k === trace.length - 1;
      const own = this.work.tabs().find((o) => 'stored' in o && o.stored()?.toLowerCase() === x.program.toLowerCase());
      const text = own && 'lines' in own ? (own.lines()[x.line - 1] ?? '').trim() : x.program;
      const wait = last && s.state === 'paused';
      return { line: x.line, text, wait, said: wait ? 'waiting for you' : x.said || 'done' };
    });
  });

  protected readonly opened = computed(() => this.code.runner.now()?.commands[this.open()] ?? null);
  protected readonly rows = computed(() => {
    const o = this.opened();
    return o?.columns ? new SentRows(o.columns, o.rows ?? []) : null;
  });

  protected readonly messages = computed(() => {
    const s = this.code.runner.now();
    if (!s) return [];
    const out = s.commands.flatMap((c) => (c.notice ? [`Line ${c.line}: ${c.notice}`] : []));
    for (const n of s.not_done) {
      out.push(n.what === 'commit' ? 'COMMIT was not done: this was a test run.' : `The ${n.what} ${n.name ?? ''} would have run after the commit${n.table ? `, for ${n.table}` : ''}${n.times && n.times > 1 ? `, ${count(n.times)} times` : ''}. In a test run it does not.`);
    }
    return out;
  });

  protected readonly end = computed(() => {
    const s = this.code.runner.now();
    return s ? endWords(s.commands, s.trial, s.state === 'done') : '';
  });

  protected key(e: KeyboardEvent): void {
    const step = e.key === 'ArrowRight' ? 1 : e.key === 'ArrowLeft' ? -1 : 0;
    if (!step) return;
    const all = this.pages();
    const next = all[(all.findIndex((p) => p.name === this.page()) + step + all.length) % all.length]!;
    e.preventDefault();
    this.page.set(next.name);
    document.getElementById(`results-${next.name}`)?.focus();
  }
}
