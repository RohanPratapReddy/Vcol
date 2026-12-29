import { Component, computed, effect, inject, linkedSignal, signal, untracked } from '@angular/core';
import { literal, nameWord } from '../data/code';
import { gridColumns } from '../data/schema';
import { quote } from '../data/sql';
import { Calling, Code } from '../state/code';
import { Dialog } from '../ui/dialog';
import { Connection } from '../wire/connection';
import type { Cell } from '../wire/messages';

/** A program does not run by itself: this asks for the command that calls it, or that changes a row so that a trigger runs. */
@Component({
  selector: 'v-calling',
  imports: [Dialog],
  template: `
    @if (code.calling(); as c) {
      <v-dialog [title]="(code.real() ? 'Run ' : 'Try ') + c.program.name" (closed)="code.calling.set(null)">
        <form (submit)="$event.preventDefault(); run(c)">
          <p>{{ words(c) }}</p>
          <label class="dialog-field">Command<textarea #t class="field code" rows="4" spellcheck="false" autofocus [value]="sql()" (input)="sql.set(t.value)"></textarea></label>
          @if (note(); as n) {
            <p class="warn-text">{{ n }}</p>
          }
          <p>{{ code.real() ? 'This is a real run: what changes stays.' : 'This is a test run: everything is undone at the end.' }}</p>
          <div class="dialog-foot">
            <button type="button" class="button" (click)="code.calling.set(null)">Cancel</button>
            <button type="submit" class="button main" [disabled]="!sql().trim()">{{ code.real() ? 'Run' : 'Try' }}</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class CallingWindow {
  protected readonly code = inject(Code);
  private readonly link = inject(Connection);
  protected readonly sql = signal('');
  protected readonly note = signal<string | null>(null);

  constructor() {
    effect(() => {
      const c = this.code.calling();
      untracked(() => {
        this.sql.set('');
        this.note.set(null);
        if (c) void this.propose(c);
      });
    });
  }

  protected words(c: Calling): string {
    const h = c.program.head;
    if (c.program.kind === 'trigger') return `It runs when ${c.program.table} changes. This is a sample change of one row; write another one if you like.`;
    const p = h?.parameters ?? [];
    return p.length ? `Its values: ${p.map((x) => `${x.name} ${x.type}${x.mode === 'in' ? '' : ` (${x.mode})`}`).join(', ')}.` : 'It takes no values.';
  }

  private async propose(c: Calling): Promise<void> {
    const h = c.program.head;
    const name = nameWord(c.program.name);
    if (c.program.kind !== 'trigger') {
      const values = (h?.parameters ?? []).map((p) => (p.mode === 'out' ? 'NULL' : /^(INT|BIGINT|SMALLINT|DECIMAL|NUMERIC|FLOAT|DOUBLE|REAL)/i.test(p.type) ? '1' : /^BOOL/i.test(p.type) ? 'TRUE' : /^(TEXT|CHAR|VARCHAR)/i.test(p.type) ? "'text'" : 'NULL')).join(', ');
      this.sql.set(c.program.kind === 'function' ? `SELECT ${name}(${values});` : `CALL ${name}(${values});`);
      return;
    }
    const table = c.program.table ?? '';
    const info = c.tab.file.table(c.program.database, table);
    if (!info) return;
    const columns = gridColumns(info).filter((x) => x.kind !== 'bytes' && x.kind !== 'other' && !(x.input?.locked));
    const row = new Map<string, string>();
    try {
      const a = await this.link.query(c.tab.file.no(), `SELECT * FROM ${quote(table)} LIMIT 1`, { database: c.program.database, first: 1 });
      const b = a.batches[0];
      if (b?.rows) for (const [k, name] of (a.head?.names ?? []).entries()) {
        const x = b.columns[k];
        if (x) row.set(name, literal({ value: (x.values[0] ?? null) as Cell, type: x.types?.[0] ?? x.type }));
      }
    } catch {
      // without a row the command has places to fill in
    }
    if (this.code.calling() !== c || this.sql()) return;
    if (!row.size && !h?.events?.includes('insert')) this.note.set(`${table} has no rows, so this change would find nothing, and the trigger would not run.`);
    const at = (n: string): string => row.get(n) ?? 'NULL';
    const keys = columns.filter((x) => x.key);
    const where = (keys.length ? keys : columns.slice(0, 1)).map((x) => `${nameWord(x.name)} = ${at(x.name)}`).join(' AND ');
    const event = h?.events?.[0] ?? 'update';
    if (event === 'delete') this.sql.set(`DELETE FROM ${nameWord(table)} WHERE ${where};`);
    else if (event === 'insert') {
      // a key that is there already would be refused before the trigger runs
      const own = columns.filter((x) => !(x.key && x.input?.start === 'next number'));
      this.sql.set(`INSERT INTO ${nameWord(table)} (${own.map((x) => nameWord(x.name)).join(', ')})\nVALUES (${own.map((x) => (x.key && /^\d+$/.test(at(x.name)) ? String(BigInt(at(x.name)) + 1_000_000n) : at(x.name))).join(', ')});`);
    } else {
      const wanted = h?.columns?.[0];
      const x = columns.find((k) => k.name === wanted) ?? columns.find((k) => !k.key) ?? columns[0];
      if (x) this.sql.set(`UPDATE ${nameWord(table)} SET ${nameWord(x.name)} = ${at(x.name)}\nWHERE ${where};`);
    }
  }

  protected run(c: Calling): void {
    const sql = this.sql().trim();
    if (sql) void this.code.callWith(c, sql);
  }
}

@Component({
  selector: 'v-rename-program',
  imports: [Dialog],
  template: `
    @if (code.renaming(); as r) {
      <v-dialog [title]="'Another name for ' + r.program.name" (closed)="code.renaming.set(null)">
        <form (submit)="$event.preventDefault(); run()">
          <label class="dialog-field">Name<input #n class="field" type="text" spellcheck="false" autocomplete="off" autofocus [value]="name()" (input)="name.set(n.value)" /></label>
          <p>Programs that call it by its old name do not find it any more.</p>
          @if (problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" (click)="code.renaming.set(null)">Cancel</button>
            <button type="submit" class="button main" [disabled]="!fits() || busy()">Rename</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class RenameProgram {
  protected readonly code = inject(Code);
  protected readonly name = linkedSignal(() => this.code.renaming()?.program.name ?? '');
  protected readonly problem = linkedSignal<unknown, string | null>({ source: this.code.renaming, computation: () => null });
  protected readonly busy = signal(false);
  protected readonly fits = computed(() => !!this.name().trim() && this.name().trim() !== this.code.renaming()?.program.name);

  protected async run(): Promise<void> {
    const r = this.code.renaming();
    if (!r || !this.fits() || this.busy()) return;
    this.busy.set(true);
    const wrong = await this.code.alter(r.file, r.program, { to: this.name().trim() });
    this.busy.set(false);
    if (wrong) this.problem.set(`Nothing was changed: ${wrong}`);
    else this.code.renaming.set(null);
  }
}
