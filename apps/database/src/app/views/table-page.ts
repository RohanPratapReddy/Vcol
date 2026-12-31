import { Component, ElementRef, computed, inject, input, signal, viewChild } from '@angular/core';
import { count, plural, size, when } from '../data/format';
import { columnLines, ruleLines } from '../data/schema';
import { NO_FILTER } from '../data/sql';
import { Grid } from '../grid/grid';
import { Exports } from '../state/exports';
import { History } from '../state/history';
import { PageName, TableTab, Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Connection, messageOf } from '../wire/connection';
import { ColumnForm, RuleForm } from './build-forms';
import { ConflictWindow, RefusedList, SaveBar } from './changes';
import { ValuePane } from './value-pane';

@Component({
  selector: 'v-table-page',
  imports: [ColumnForm, ConflictWindow, Grid, Icon, RefusedList, RuleForm, SaveBar, ValuePane],
  host: { class: 'table-page' },
  template: `
    <div class="page-tabs" role="tablist" aria-label="Views of the table" (keydown)="key($event)">
      @for (p of pages(); track p.name) {
        <button
          type="button"
          role="tab"
          [id]="(active() ? 'page-' : 'beside-') + p.name"
          [attr.aria-selected]="tab().page() === p.name"
          [class.chosen]="tab().page() === p.name"
          [tabindex]="tab().page() === p.name ? 0 : -1"
          (click)="open(p.name)"
        >
          {{ p.word }}
        </button>
      }
    </div>

    @if (tab().gone()) {
      <div class="message">
        <h2>{{ tab().name }} is not there any more</h2>
        <p>It was deleted or has another name now.</p>
        <button type="button" class="button main" (click)="work.closeTab(tab())">Close</button>
      </div>
    } @else {
      @switch (tab().page()) {
        @case ('rows') {
          <div class="rows-page">
            <div class="rows-side">
              @if (tab().rows.problem(); as p) {
                <div class="message" role="alert">
                  <h2>The rows cannot be shown</h2>
                  <p>{{ p }}</p>
                  <button type="button" class="button main" (click)="work.refresh()">Try again</button>
                  @if (tab().rows.keeps) {
                    <button type="button" class="button" (click)="all()">Show all rows</button>
                  }
                </div>
              } @else if (tab().rows.total() === 0 && !tab().edits.added().length) {
                <div class="message">
                  @if (tab().rows.keeps && tab().info()?.rows) {
                    <h2>No row fits the filter</h2>
                    <p>The table has {{ rowsWord() }}.</p>
                    <button type="button" class="button main" (click)="all()">Show all rows</button>
                  } @else {
                    <h2>{{ tab().name }} has no rows yet</h2>
                    @if (!tab().edits.table()) {
                      <button type="button" class="button main" (click)="work.addRow(tab())">Add row</button>
                    }
                  }
                </div>
              } @else {
                <v-grid [tab]="tab()" />
              }
              @if (tab().edits.note(); as n) {
                <div class="notice" role="alert"><p>{{ n }}</p><button type="button" class="button" (click)="tab().edits.note.set(null)">Close</button></div>
              }
              @if (tab().edits.refused().length) {
                <v-refused [tab]="tab()" />
              }
              @if (tab().edits.conflicts().length) {
                <v-conflict [tab]="tab()" />
              }
              <div class="rows-foot">
                <span>{{ work.rangeText(tab()) }}</span>
                <button type="button" class="plain small" title="One screen up" aria-label="One screen up" [disabled]="!tab().range()[0]" (click)="grid()?.byScreen(-1)">
                  <v-icon name="before" />
                </button>
                <button type="button" class="plain small" title="One screen down" aria-label="One screen down" [disabled]="tab().range()[1] >= (tab().rows.total() ?? 0)" (click)="grid()?.byScreen(1)">
                  <v-icon name="after" />
                </button>
                <v-save-bar [tab]="tab()" />
              </div>
            </div>
            @if (work.valueOpen() && active()) {
              <v-value-pane [tab]="tab()" />
            }
          </div>
        }
        @case ('columns') {
          <div class="lines-page">
            @if (active() && work.form(); as f) {
              <v-column-form [tab]="tab()" [column]="f === 'change' ? (columns()[tab().line()]?.name ?? null) : null" />
            }
            <table class="lines chooses">
              <thead><tr><th>Name</th><th>Type</th><th>Key</th><th>May be empty</th><th>Default</th><th>Rule</th></tr></thead>
              <tbody>
                @for (c of columns(); track c.name) {
                  <tr tabindex="0" [class.chosen]="tab().line() === $index" [attr.aria-selected]="tab().line() === $index" (click)="line($index)" (keydown.enter)="line($index)" (dblclick)="change($index)">
                    <td class="code">{{ c.name }}</td><td class="code mid">{{ c.type }}</td><td>{{ c.key }}</td><td>{{ c.empty }}</td><td>{{ c.default }}</td><td>{{ c.rule }}</td>
                  </tr>
                }
              </tbody>
            </table>
          </div>
        }
        @case ('rules') {
          <div class="lines-page">
            @if (active() && work.form()) {
              <v-rule-form [tab]="tab()" />
            }
            @if (rules().length) {
              <table class="lines chooses">
                <thead><tr><th>Kind</th><th>Columns</th><th>Rule</th></tr></thead>
                <tbody>
                  @for (r of rules(); track $index) {
                    <tr tabindex="0" [class.chosen]="tab().line() === $index" [attr.aria-selected]="tab().line() === $index" (click)="line($index)" (keydown.enter)="line($index)"><td>{{ r.kind }}</td><td class="code">{{ r.columns }}</td><td>{{ r.rule }}</td></tr>
                  }
                </tbody>
              </table>
              <p class="lines-note">A new rule is tested on all rows first. If one row breaks it, nothing changes.</p>
            } @else if (!active() || !work.form()) {
              <div class="message"><h2>{{ tab().name }} has no rules</h2></div>
            }
            @if (tab().info()?.read_only; as why) {
              <p class="lines-note">This table can only be read here: {{ why }}</p>
            }
          </div>
        }
        @case ('storage') {
          <div class="lines-page">
            @for (g of storage(); track g.title) {
              <h2 class="facts-title">{{ g.title }}</h2>
              <dl class="facts">
                @for (f of g.facts; track f[0]) {
                  <div><dt>{{ f[0] }}</dt><dd>{{ f[1] }}</dd></div>
                }
              </dl>
            }
            <div class="storage-foot">
              <button type="button" class="button" [disabled]="!work.files.up(tab().file)" (click)="exports.backUp(tab().file)">Back up</button>
              <button type="button" class="button" [disabled]="busy() !== null || !work.files.up(tab().file)" (click)="give()">Give space back</button>
              <button type="button" class="button" [disabled]="busy() !== null || !work.files.up(tab().file)" (click)="verify()">Check every byte</button>
              <button type="button" class="button" (click)="work.area.set('history')">History</button>
            </div>
            @if (busy() ?? said(); as s) {
              <p class="lines-note" role="status">{{ s }}</p>
            }
          </div>
        }
      }
    }
  `,
})
export class TablePage {
  readonly tab = input.required<TableTab>();
  protected readonly work = inject(Workspace);
  protected readonly link = inject(Connection);
  protected readonly exports = inject(Exports);
  private readonly history = inject(History);
  /** Of two tables side by side the one that is used now. */
  protected readonly active = computed(() => this.work.now() === this.tab());
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  protected readonly grid = viewChild(Grid);
  protected readonly busy = signal<string | null>(null);
  protected readonly said = signal<string | null>(null);

  protected readonly pages = computed<readonly { name: PageName; word: string }[]>(() =>
    this.tab().isView
      ? [{ name: 'rows', word: 'Rows' }]
      : [{ name: 'rows', word: 'Rows' }, { name: 'columns', word: 'Columns' }, { name: 'rules', word: 'Rules' }, { name: 'storage', word: 'Storage' }],
  );
  private readonly tables = computed(() => this.tab().file.contents().get(this.tab().database)?.tables ?? []);
  protected readonly columns = computed(() => {
    const t = this.tab().info();
    return t ? columnLines(t, this.tables()) : [];
  });
  protected readonly rules = computed(() => {
    const t = this.tab().info();
    return t ? ruleLines(t, this.tables()) : [];
  });
  protected readonly rowsWord = computed(() => plural(this.tab().info()?.rows ?? 0, 'row'));

  protected readonly storage = computed(() => {
    const t = this.tab().info();
    const f = this.tab().file;
    const s = f.state();
    if (!t) return [];
    // only a file with a history knows when it was backed up
    const h = this.history.of(f)?.state;
    const backup: (readonly [string, string])[] = h?.on ? [['Last backup', h.backup ? `${when(h.backup)}${h.changed_since_backup ? ', changed since then' : ', nothing has changed since then'}` : 'none since the history was turned on']] : [];
    const by = t.storage?.by ? ` by ${t.storage.by}` : '';
    return [
      {
        title: `Table ${t.name}`,
        facts: [
          ['Rows', count(t.rows)],
          ['Size', size(t.bytes)],
          ['Stored as', t.segments === 1 ? 'one piece' : plural(t.segments, 'piece')],
          ['Partitions', t.partitions ? `${count(t.partitions)}${by}` : 'none'],
        ] as const,
      },
      ...(s ? [{ title: `File ${f.name}`, facts: [['Size', size(s.bytes)], ['Space to give back', size(s.dead)], ...backup] as const }] : []),
    ];
  });

  protected line(k: number): void {
    this.tab().line.set(k);
  }

  protected change(k: number): void {
    if (this.tab().info()?.read_only) return;
    this.line(k);
    this.work.form.set('change');
  }

  protected async give(): Promise<void> {
    const f = this.tab().file;
    const before = f.state()?.bytes ?? 0;
    this.busy.set('Giving space back');
    try {
      await this.work.files.tidy(f);
      const less = before - (f.state()?.bytes ?? 0);
      this.said.set(less > 0 ? `${f.name} is ${size(less)} smaller.` : `There was nothing to give back in ${f.name}.`);
    } catch (e) {
      this.said.set(`Nothing was changed: ${messageOf(e)}`);
    } finally {
      this.busy.set(null);
    }
  }

  protected async verify(): Promise<void> {
    const f = this.tab().file;
    this.busy.set('Reading every byte');
    try {
      const wrong = await this.work.files.verify(f);
      const n = Array.isArray(wrong) ? wrong.length : 0;
      this.said.set(n ? `${plural(n, 'place')} in ${f.name} ${n === 1 ? 'is' : 'are'} damaged: ${JSON.stringify(wrong).slice(0, 600)}` : `Every byte of ${f.name} is right.`);
    } catch (e) {
      this.said.set(messageOf(e));
    } finally {
      this.busy.set(null);
    }
  }

  protected open(p: PageName): void {
    this.work.panel.set(null);
    this.work.form.set(null);
    this.tab().line.set(-1);
    this.said.set(null);
    this.tab().page.set(p);
  }

  protected all(): void {
    this.work.choose(this.tab(), NO_FILTER, this.tab().rows.sort());
  }

  protected key(e: KeyboardEvent): void {
    const step = e.key === 'ArrowRight' ? 1 : e.key === 'ArrowLeft' ? -1 : 0;
    if (!step) return;
    const all = this.pages();
    const at = all.findIndex((p) => p.name === this.tab().page());
    const next = all[(at + step + all.length) % all.length]!;
    e.preventDefault();
    this.open(next.name);
    this.host.querySelector<HTMLElement>(`[id$="-${next.name}"][role=tab]`)?.focus();
  }
}
