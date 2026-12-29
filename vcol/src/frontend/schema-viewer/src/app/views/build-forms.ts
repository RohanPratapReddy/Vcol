import { Component, computed, inject, input, linkedSignal, signal } from '@angular/core';
import { Draft, LinkTarget, NewRule, addRule, alterColumn, changed, columnText, draftOf, name, newDraft, targets } from '../data/ddl';
import { plural } from '../data/format';
import { wordsOf } from '../state/edits';
import { TableTab, Workspace } from '../state/workspace';
import { Sql } from '../ui/sql';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { DraftRow } from './draft-row';

/** The message of a refused change of the table, with the first rows that stand in the way. */
export function refusal(e: unknown): string {
  if (!(e instanceof VcolError) || !e.faults.length) return messageOf(e);
  const rows = e.faults.slice(0, 3).map((f) => {
    const values = Object.entries(f.values ?? {}).map(([k, v]) => `${k} ${v ?? 'null'}`).join(', ');
    return values || wordsOf(f, f.columns?.[0] ?? null);
  });
  const n = e.faults.length;
  return `${plural(n, 'row')} ${n === 1 ? 'breaks' : 'break'} it: ${rows.join('; ')}${n > rows.length ? '; and more' : ''}`;
}

const same = (a: Draft | null, b: Draft | null): boolean => JSON.stringify(a) === JSON.stringify(b);

/** Adds or changes one column. */
@Component({
  selector: 'v-column-form',
  imports: [DraftRow, Sql],
  host: { class: 'build-form' },
  template: `
    <h2>{{ now() ? 'Change ' + now()!.name : 'New column' }}</h2>
    <div class="drafts" [class.plain-drafts]="!!now()">
      <div class="draft-row draft-names" aria-hidden="true">
        <span>Name</span><span>Type</span><span>May be empty</span><span>Default</span>
        @if (!now()) {
          <span>Rule</span>
        }
      </div>
      <div class="draft-line"><v-draft-row [draft]="draft()" [targets]="to()" [keys]="false" [rules]="!now()" (changed)="set($event)" /></div>
    </div>
    @if (now()) {
      <p class="mid">Rules are changed in "Rules". Another type converts all values; if one does not fit, nothing changes.</p>
    }
    @if (command().sql.length) {
      <pre class="command"><v-sql [text]="command().sql.join(';\n')" /></pre>
    } @else {
      <p class="command mid">{{ command().problem }}</p>
    }
    @if (problem(); as p) {
      <p class="bad-text" role="alert">{{ p }}</p>
    }
    <div class="form-foot">
      <button type="button" class="button main" [disabled]="!command().sql.length || busy() || !work.files.up(tab().file)" (click)="run()">{{ now() ? 'Change' : 'Add' }}</button>
      <button type="button" class="button" (click)="work.form.set(null)">Cancel</button>
    </div>
  `,
})
export class ColumnForm {
  readonly tab = input.required<TableTab>();
  /** The column to change; missing: a new one. */
  readonly column = input<string | null>(null);
  protected readonly work = inject(Workspace);
  protected readonly link = inject(Connection);
  protected readonly problem = signal<string | null>(null);
  protected readonly busy = signal(false);
  protected readonly to = computed(() => targets(this.tab().file.contents().get(this.tab().database)?.tables ?? []));
  protected readonly now = computed<Draft | null>(() => {
    const t = this.tab().info();
    const c = this.column();
    return t && c ? draftOf(t, c) : null;
  }, { equal: same }); // a refresh of the file must not take away what is being typed
  protected readonly draft = linkedSignal<Draft>(() => this.now() ?? newDraft());
  protected set(more: Partial<Draft>): void {
    this.problem.set(null);
    this.draft.update((d) => changed(d, more));
  }

  protected readonly command = computed<{ sql: readonly string[]; problem: string }>(() => {
    try {
      const was = this.now();
      const sql = was ? alterColumn(this.tab().name, was, this.draft()) : [`ALTER TABLE ${name(this.tab().name)} ADD COLUMN ${columnText(this.draft(), false)}`];
      return { sql, problem: 'Nothing is different yet.' };
    } catch (e) {
      return { sql: [], problem: messageOf(e) };
    }
  });

  protected async run(): Promise<void> {
    if (this.busy()) return;
    this.busy.set(true);
    this.problem.set(null);
    try {
      await this.work.build(this.tab(), this.command().sql);
      this.work.form.set(null);
    } catch (e) {
      this.problem.set(`Nothing was changed. ${refusal(e)}`);
    } finally {
      this.busy.set(false);
    }
  }
}

/** Adds a rule. */
@Component({
  selector: 'v-rule-form',
  imports: [Sql],
  host: { class: 'build-form' },
  template: `
    <h2>New rule</h2>
    <div class="form-line">
      <label class="narrow">
        Kind
        <select #k class="field" (change)="kind.set($any(k.value))">
          <option value="check">Check</option>
          <option value="unique">Unique</option>
          <option value="link">Link</option>
          <option value="key" [disabled]="hasKey()">Key</option>
        </select>
      </label>
      @switch (kind()) {
        @case ('check') {
          <label class="wide">Condition<input #t class="field code" type="text" spellcheck="false" placeholder="amount > 0" [value]="test()" (input)="test.set(t.value)" /></label>
        }
        @case ('link') {
          <label class="narrow">
            Column
            <select #c class="field code" (change)="column.set(c.value)">
              <option value=""></option>
              @for (n of names(); track n) {
                <option [value]="n">{{ n }}</option>
              }
            </select>
          </label>
          <label>
            Must be in
            <select #g class="field" (change)="target.set(to()[+g.value] ?? null)">
              <option value="-1"></option>
              @for (x of to(); track $index) {
                <option [value]="$index">{{ x.table }}, {{ x.column }}</option>
              }
            </select>
          </label>
        }
        @default {
          <fieldset class="picks">
            <legend>Columns</legend>
            @for (n of names(); track n) {
              <label class="code"><input type="checkbox" [checked]="picked().includes(n)" (change)="pick(n)" />{{ n }}</label>
            }
          </fieldset>
        }
      }
    </div>
    @if (command().sql; as sql) {
      <pre class="command"><v-sql [text]="sql" /></pre>
    } @else {
      <p class="command mid">{{ command().problem }}</p>
    }
    @if (problem(); as p) {
      <p class="bad-text" role="alert">{{ p }}</p>
    }
    <div class="form-foot">
      <button type="button" class="button main" [disabled]="!command().sql || busy() || !work.files.up(tab().file)" (click)="run()">Add</button>
      <button type="button" class="button" (click)="work.form.set(null)">Cancel</button>
    </div>
  `,
})
export class RuleForm {
  readonly tab = input.required<TableTab>();
  protected readonly work = inject(Workspace);
  protected readonly link = inject(Connection);
  protected readonly kind = signal<NewRule['kind']>('check');
  protected readonly test = signal('');
  protected readonly column = signal('');
  protected readonly target = signal<LinkTarget | null>(null);
  protected readonly picked = signal<readonly string[]>([]);
  protected readonly problem = signal<string | null>(null);
  protected readonly busy = signal(false);
  protected readonly names = computed(() => (this.tab().info()?.columns ?? []).map((c) => c.name));
  protected readonly hasKey = computed(() => !!this.tab().info()?.rules?.key?.length);
  protected readonly to = computed(() => targets(this.tab().file.contents().get(this.tab().database)?.tables ?? []));
  protected readonly command = computed<{ sql?: string; problem?: string }>(() => {
    const t = this.tab().info();
    if (!t) return {};
    const kind = this.kind();
    try {
      if (kind === 'check') return { sql: addRule(t, { kind, test: this.test() }) };
      if (kind === 'link') return { sql: addRule(t, { kind, column: this.column(), to: this.target() }) };
      return { sql: addRule(t, { kind, columns: this.picked() }) };
    } catch (e) {
      return { problem: messageOf(e) };
    }
  });

  protected pick(n: string): void {
    this.picked.update((all) => (all.includes(n) ? all.filter((x) => x !== n) : [...all, n]));
  }

  protected async run(): Promise<void> {
    const sql = this.command().sql;
    if (!sql || this.busy()) return;
    this.busy.set(true);
    this.problem.set(null);
    try {
      await this.work.build(this.tab(), [sql]);
      this.work.form.set(null);
    } catch (e) {
      this.problem.set(`Nothing was changed. ${refusal(e)}`);
    } finally {
      this.busy.set(false);
    }
  }
}
