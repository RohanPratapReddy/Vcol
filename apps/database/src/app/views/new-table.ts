import { Component, computed, inject, signal } from '@angular/core';
import { Draft, NEXT, changed, createTable, newDraft, targets } from '../data/ddl';
import { Code } from '../state/code';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Sql } from '../ui/sql';
import { Connection, messageOf } from '../wire/connection';
import { DraftRow } from './draft-row';

@Component({
  selector: 'v-new-table',
  imports: [DraftRow, Icon, Sql],
  host: { class: 'form-page' },
  template: `
    <h1>New table</h1>
    <div class="form-line">
      <label>Name<input #name class="field" type="text" spellcheck="false" autocomplete="off" [value]="table()" (input)="table.set(name.value)" /></label>
      <label class="narrow">
        Database
        <select #db class="field" (change)="choose(db.value)">
          @for (d of databases(); track d) {
            <option [value]="d" [selected]="d === database()">{{ d }}</option>
          }
        </select>
      </label>
    </div>
    <h2>Columns</h2>
    <div class="drafts">
      <div class="draft-row draft-names" aria-hidden="true"><span>Name</span><span>Type</span><span>Key</span><span>May be empty</span><span>Default</span><span>Rule</span></div>
      @for (d of drafts(); track $index; let k = $index) {
        <div class="draft-line">
          <v-draft-row [draft]="d" [targets]="to()" (changed)="set(k, $event)" />
          <button type="button" class="plain small" title="Remove" [attr.aria-label]="'Remove column ' + d.name" (click)="remove(k)"><v-icon name="close" /></button>
        </div>
      }
    </div>
    <datalist id="next-number"><option value="next number"></option></datalist>
    <button type="button" class="button" (click)="drafts.set([...drafts(), draft()])">Add column</button>
    <h2>The command</h2>
    @if (command().sql; as sql) {
      <pre class="command" tabindex="0"><v-sql [text]="sql" /></pre>
    } @else {
      <p class="command mid">{{ command().problem }}</p>
    }
    @if (problem(); as p) {
      <p class="bad-text" role="alert">{{ p }}</p>
    }
    <div class="form-foot">
      <button type="button" class="button main" [disabled]="!command().sql || busy() || !work.files.up(work.files.active())" (click)="create()">Create</button>
      <button type="button" class="button" [disabled]="!command().sql || busy() || !work.files.up(work.files.active()) || !!work.files.fixed(work.files.active()!)" title="Writes the command at the end of the commands of the file; it runs later" (click)="put()">Add to commands</button>
      <button type="button" class="button" (click)="work.home()">Cancel</button>
    </div>
  `,
})
export class NewTable {
  protected readonly work = inject(Workspace);
  protected readonly link = inject(Connection);
  private readonly code = inject(Code);
  protected readonly draft = newDraft;
  protected readonly table = signal('');
  protected readonly drafts = signal<readonly Draft[]>([newDraft({ name: 'id', type: 'INT', key: true, empty: false, start: NEXT }), newDraft()]);
  protected readonly problem = signal<string | null>(null);
  protected readonly busy = signal(false);
  private readonly file = this.work.files.active;
  protected readonly databases = computed(() => (this.file()?.databases() ?? []).map((d) => d.name));
  private readonly wanted = signal('');
  protected readonly database = computed(() => {
    const t = this.work.tab();
    if (this.databases().includes(this.wanted())) return this.wanted();
    return t && t.file === this.file() ? t.database : (this.databases()[0] ?? '');
  });
  protected readonly to = computed(() => targets(this.file()?.contents().get(this.database())?.tables ?? []));
  protected readonly command = computed<{ sql?: string; problem?: string }>(() => {
    try {
      return { sql: createTable(this.table().trim(), this.drafts()) };
    } catch (e) {
      return { problem: messageOf(e) };
    }
  });

  protected set(k: number, more: Partial<Draft>): void {
    this.problem.set(null);
    this.drafts.update((all) => all.map((x, n) => (n === k ? changed(x, more) : x)));
  }

  protected remove(k: number): void {
    this.drafts.update((all) => all.filter((_, n) => n !== k));
  }

  protected choose(database: string): void {
    this.wanted.set(database);
    const f = this.file();
    // its tables are needed for the links
    if (f && !f.contents().has(database)) this.work.files.loadDatabase(f, database).catch((e: unknown) => this.problem.set(messageOf(e)));
  }

  protected async put(): Promise<void> {
    const f = this.file();
    const sql = this.command().sql;
    if (!f || !sql || this.busy()) return;
    this.busy.set(true);
    this.problem.set(null);
    try {
      await this.code.addCommand(f, sql);
    } catch (e) {
      this.problem.set(`Nothing was added: ${messageOf(e)}`);
    } finally {
      this.busy.set(false);
    }
  }

  protected async create(): Promise<void> {
    const f = this.file();
    const sql = this.command().sql;
    if (!f || !sql || this.busy()) return;
    this.busy.set(true);
    this.problem.set(null);
    try {
      await this.work.files.build(f, this.database(), [sql]);
      if (this.work.area() === 'new-table') this.work.openTable(f, this.database(), this.table().trim(), false);
    } catch (e) {
      this.problem.set(`Nothing was created: ${messageOf(e)}`);
    } finally {
      this.busy.set(false);
    }
  }
}
