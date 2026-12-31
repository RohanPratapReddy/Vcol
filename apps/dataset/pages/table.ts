import { Component, computed, effect, inject, input, resource, signal, untracked, viewChild } from '@angular/core';
import { copyText, count, plural, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import type { Page } from '../../../packages/common/frame/use';
import { ask, askText } from '../../../packages/common/ui/ask';
import { Icon } from '../../../packages/common/ui/icon';
import { Col, List } from '../../../packages/common/ui/list';
import type { MenuItem } from '../../../packages/common/ui/menu';
import { Kv, Pick, Seg, Tick } from '../../../packages/common/ui/parts';
import { Area, CellAt, Grid, GridCol } from '../grid';
import { Column, Cond, Dataset, Obj, isConflict } from '../model';
import { Edits, Rows } from '../rows';
import type { DatasetUse } from '../spreadsheet';
import { Cls, Look, SIGN, Unfit, Val, asNumber, numberIn, numberText, pasted, shown, take } from '../values';
import { ChartFrom } from './chart-from';

/** A table that is open: its rows, and what was typed. */
export class TableDraft {
  page: Page | null = null;
  readonly rows: Rows;
  readonly view = signal('Rows');
  /** Column whose look is being set, and how it would be. */
  readonly looks = signal('');
  readonly trial = signal<Look>({});
  readonly saving = signal(false);
  grid: Grid | null = null;
  constructor(
    readonly u: DatasetUse,
    readonly d: Dataset,
    readonly table: string,
    readonly edits: Edits,
  ) {
    this.rows = new Rows(d);
    void this.rows.set(table, []);
  }
  readonly of = computed(() => this.d.table(this.table));
  readonly writes = computed(() => !!this.of() && !this.of()!.fixed);
  readonly dirty = computed(() => this.edits.count() > 0);
  readonly cols = computed<readonly GridCol[]>(() => this.rows.columns().map((c) => {
    const look = this.looks() === c.name ? this.trial() : this.d.look(this.table, c.name);
    return { ...c, look, note: look.unit?.trim() ?? '' };
  }));
  marks(): void {
    this.page?.mark.set(this.dirty());
  }
  undo(): void {
    this.edits.undo();
  }
  redo(): void {
    this.edits.redo();
  }
  addRow(): void {
    this.view.set('Rows');
    this.edits.add();
    setTimeout(() => this.grid?.go(this.grid.count() - 1, 0));
  }
  deleteRows(): void {
    const g = this.grid;
    if (!g) return;
    const a = g.chosen();
    const gone = new Map<number, readonly Val[]>();
    for (let r = a.r0; r <= a.r1; r++) {
      const id = g.idOf(r);
      const row = id < 0 ? [] : this.rows.row(r);
      if (row) gone.set(id, row);
    }
    if (gone.size < a.r1 - a.r0 + 1) this.u.shell.say('Only rows that were seen can be deleted here. Scroll through them first, or use a filter');
    else this.edits.remove(gone);
  }
  async save(): Promise<boolean> {
    if (this.saving()) return false;
    const n = this.edits.count();
    this.saving.set(true);
    try {
      await this.d.ask({ do: 'change', table: this.table, changes: this.edits.changes(this.rows.columns(), this.d.key(this.table)) });
      this.edits.clear();
      this.u.status.set(`${plural(n, 'change')} saved`);
      await this.d.load();
      await this.rows.again();
      void this.u.figures();
      return true;
    } catch (e) {
      if (isConflict(e)) {
        const a = await ask(this.u.shell, 'Somebody else changed these rows', ['Nothing was written. Yours is still here.', e instanceof Error ? e.message : ''], [['Look at theirs, drop mine'], ['Keep mine for now', true]]);
        if (a === 0) {
          this.edits.clear();
          await this.rows.again();
        }
      } else this.u.shell.fail(e);
      return false;
    } finally {
      this.saving.set(false);
    }
  }
  chart(): void {
    const a = this.grid?.chosen();
    const names = a ? this.cols().slice(a.c0, a.c1 + 1).map((c) => c.name) : [];
    void this.u.shell.window(ChartFrom, { u: this.u, table: this.table, steps: [], columns: names.length ? names : [this.cols()[0]?.name ?? ''] });
  }
  readonly title = computed(() => this.table);
}
interface Facts2 {
  readonly name: string;
  readonly type: Cls;
  readonly empty: number;
  readonly different: number;
  readonly least: Val;
  readonly most: Val;
}

@Component({
  selector: 'd-table',
  imports: [Grid, List, Icon, Kv],
  template: `
    <div class="views" role="tablist">
      @for (t of tabs; track t) {
        <button type="button" role="tab" [attr.aria-selected]="v().view() === t" (click)="v().view.set(t)">{{ t }}</button>
      }
    </div>
    @if (v().rows.wrong(); as w) {
      <div class="note">{{ w }} <button type="button" class="link" (click)="v().rows.again()">Try again</button></div>
    }
    @if (v().of()?.fixed; as why) {
      <div class="note">{{ why }}</div>
    }
    @switch (v().view()) {
      @case ('Rows') {
        @if (paste(); as p) {
          <div class="note">{{ count(p.cells) }} cells in {{ plural(p.wide, 'column') }}. {{ p.bad.length }} {{ p.bad.length === 1 ? 'does' : 'do' }} not fit.</div>
          <div class="body">
            <h2>{{ plural(p.bad.length, 'cell') }} do not fit</h2>
            @for (b of p.bad.slice(0, 200); track $index) {
              <section class="block gap">
                <b>Row {{ b.row + 1 }}, {{ b.name }}</b>
                <p class="mut">{{ b.why }}</p>
                <div class="line">
                  <button type="button" class="btn" [class.main]="b.fix === 'empty'" (click)="mend(b, 'empty')">leave it empty</button>
                  @if (b.number !== null) {
                    <button type="button" class="btn" [class.main]="b.fix === 'number'" (click)="mend(b, 'number')">take the number: {{ b.number }}</button>
                  }
                  <button type="button" class="link" (click)="mendAll(b)">for all cells like this</button>
                </div>
              </section>
            }
            <p class="mut">Rows {{ p.row + 1 }} to {{ p.row + p.high }} are replaced. The old values can be brought back with Undo.</p>
          </div>
          <div class="foot"><span class="said">{{ plural(p.high, 'row') }}, {{ count(p.cells - p.bad.length) }} cells fit, {{ open() }} need an answer</span><button type="button" class="btn" (click)="paste.set(null)">Take the paste back</button><button type="button" class="btn main" [disabled]="open() > 0" (click)="put()">Paste with these repairs</button></div>
        } @else {
          <d-grid #g [name]="v().table" [rows]="v().rows" [cols]="v().cols()" [edits]="v().edits" [writes]="v().writes()" [offers]="offers" [(area)]="area" (colMenu)="columnMenu($event)" (cellMenu)="cellMenu($event)" (pasted)="take2($event)" (keyed)="key($event)" />
          @if (figures.value(); as f) {
            <div class="foot"><span class="said">cells <b>{{ count(f.cells) }}</b> @if (f.numbers) {&nbsp; sum <b class="num">{{ f.sum }}</b>&nbsp; mean <b class="num">{{ f.mean }}</b>&nbsp; smallest <b class="num">{{ f.least }}</b>&nbsp; largest <b class="num">{{ f.most }}</b>}</span>
              @if (f.numbers && one()) {
                <button type="button" class="link" (click)="summary()">Keep as a summary</button>
              }
            </div>
          }
          <div class="foot">
            <span class="said">Rows {{ count(g.span()[0]) }} to {{ count(g.span()[1]) }} of {{ count(g.count()) }}</span>
            <button type="button" class="sq" aria-label="Page before" (click)="g.page(-1)"><v-icon name="page-before" /></button>
            <button type="button" class="sq" aria-label="Page after" (click)="g.page(1)"><v-icon name="page-after" /></button>
            @if (v().dirty()) {
              <button type="button" class="btn" (click)="v().undo()">Undo</button>
              <button type="button" class="btn main" [disabled]="v().saving()" (click)="v().save()">Save {{ plural(v().edits.count(), 'change') }}</button>
            }
          </div>
        }
      }
      @case ('Columns') {
        <div class="body"><v-list name="Columns" whole [rows]="columns.value() ?? []" [cols]="colCols()" (menu)="columnOf($event.event, $event.row.name)" (opened)="look($event.name)" none="Counting .." /></div>
      }
      @case ('Rules') {
        <div class="body">
          <v-kv wide [of]="rules()" />
          <p class="mut gap">Links are rules too: they say which rows of two tables belong together.</p>
          <div class="line gap"><button type="button" class="btn" (click)="key2()">What makes a row unique</button><button type="button" class="btn" (click)="v().u.links()">Links</button><button type="button" class="btn" (click)="v().u.check(v().table)">Check this table</button></div>
        </div>
      }
      @case ('Storage') {
        <div class="body"><v-kv wide [of]="storage()" /></div>
      }
      @case ('Sheets') {
        <div class="body">
          <v-list name="Sheets" whole [rows]="sheets()" [cols]="sheetCols" (opened)="v().u.show($event)" none="No sheet is made from this table yet." />
          <div class="line gap"><button type="button" class="btn" (click)="v().u.sheetFrom(v().table)">New sheet</button></div>
        </div>
      }
    }
  `,
})
export class TablePage {
  readonly u = input.required<DatasetUse>();
  readonly v = input.required<TableDraft>();
  private readonly shell = inject(Shell);
  protected readonly grid = viewChild(Grid);
  protected readonly tabs = ['Rows', 'Columns', 'Rules', 'Storage', 'Sheets'];
  protected readonly count = count;
  protected readonly plural = plural;
  protected readonly area = signal<Area | null>(null);
  protected readonly one = computed(() => {
    const a = this.area();
    return !!a && a.c0 === a.c1;
  });
  constructor() {
    effect(() => {
      const g = this.grid();
      this.v().grid = g ?? null;
    });
    effect(() => {
      this.v().dirty();
      untracked(() => this.v().marks());
    });
    effect(() => {
      const a = this.area();
      const n = a ? (a.r1 - a.r0 + 1) * (a.c1 - a.c0 + 1) : 0;
      const s = untracked(this.u().status);
      if (n > 1) this.u().status.set(`${plural(n, 'cell')} chosen`);
      else if (/ cells chosen$/.test(s)) this.u().status.set(untracked(() => this.v().dirty()) ? 'Not saved yet' : 'Everything is saved');
    });
    // others wrote, or the file was read again
    effect(() => {
      if (this.v().d.state() > 1) untracked(() => void this.v().rows.again());
    });
  }
  protected readonly offers = async (column: string): Promise<readonly (readonly [string, string])[]> => {
    const d = this.v().d;
    const l = d.links().find((x) => x.text.from[0] === this.v().table && x.text.from[1] === column);
    if (l) {
      const [table, key] = l.text.to;
      const g = await d.rowsOf(table, [], { start: 0, count: 500 });
      const at = g.columns.findIndex((c) => c.name === key);
      return g.rows.map((r) => [String(r[at]), r.filter((_, k) => k !== at).slice(0, 2).map(String).join(', ')]);
    }
    const c = this.v().rows.columns().find((x) => x.name === column);
    if (c?.type !== 'text') return [];
    const seen = await d.values(this.v().table, column, [], '', 12);
    return seen.more ? [] : seen.values.filter(([x]) => x !== null).map(([x, n]) => [String(x), plural(n, 'row')]);
  };

  // ---- what the chosen cells come to
  protected readonly figures = resource({
    params: () => ({ a: this.area(), state: this.v().rows.state(), n: this.v().edits.count() }),
    loader: async ({ params: { a }, abortSignal }) => {
      const g = this.grid();
      if (!a || !g || (a.r0 === a.r1 && a.c0 === a.c1)) return null;
      await new Promise((ok) => setTimeout(ok, 120));
      if (abortSignal.aborted) return null;
      const cells = (a.r1 - a.r0 + 1) * (a.c1 - a.c0 + 1);
      const col = this.v().cols()[a.c0]!;
      const look = { places: 2, ...col.look };
      const say = (n: number): string => numberText(n, look);
      const whole = a.r0 === 0 && a.r1 >= g.count() - 1;
      if (whole && a.c0 === a.c1 && !this.v().dirty()) {
        if (col.type !== 'number') return { cells, numbers: 0, sum: '', mean: '', least: '', most: '' };
        const x = await this.v().d.rowsOf(this.v().table, [{ do: 'group', by: [], values: ['sum', 'average', 'min', 'max'].map((k) => ({ column: col.name, do: k, name: k })) }], { count: 1, stop: abortSignal });
        const r = x.rows[0]?.map(asNumber) ?? [];
        return { cells, numbers: 1, sum: say(r[0]!), mean: say(r[1]!), least: say(r[2]!), most: say(r[3]!) };
      }
      if (cells > 200000) return { cells, numbers: 0, sum: '', mean: '', least: '', most: '' };
      const nums: number[] = [];
      for (let r = a.r0; r <= a.r1; r++) for (let c = a.c0; c <= a.c1; c++) {
        if (this.v().cols()[c]?.type !== 'number') continue;
        const n = asNumber(g.value(r, c));
        if (!Number.isNaN(n)) nums.push(n);
      }
      const sum = nums.reduce((x, y) => x + y, 0);
      return { cells, numbers: nums.length, sum: say(sum), mean: say(sum / nums.length), least: say(nums.reduce((x, y) => Math.min(x, y), Infinity)), most: say(nums.reduce((x, y) => Math.max(x, y), -Infinity)) };
    },
  });
  protected summary(): void {
    const c = this.v().cols()[this.area()?.c0 ?? 0]!;
    this.v().u.editSummary(0, this.v().table, `=SUM([${c.name}])`);
  }

  // ---- paste
  protected readonly paste = signal<{ readonly row: number; readonly col: number; readonly high: number; readonly wide: number; readonly cells: number; readonly values: readonly (readonly (Val | undefined)[])[]; readonly bad: readonly Bad[] } | null>(null);
  protected readonly open = computed(() => this.paste()?.bad.filter((b) => !b.fix).length ?? 0);
  protected take2(e: { readonly text: string; readonly row: number; readonly col: number }): void {
    const cols = this.v().cols();
    let t = pasted(e.text).map((r) => r.slice(0, cols.length - e.col));
    if (!t.length) return;
    // names in the first line are not a row
    if (t.length > 1 && t[0]!.every((x, k) => x.trim().toLowerCase() === cols[e.col + k]!.name.toLowerCase())) t = t.slice(1);
    const bad: Bad[] = [];
    const values = t.map((r, y) => r.map((x, k) => {
      const c = cols[e.col + k]!;
      try {
        return take(x, c.type);
      } catch (err) {
        if (!(err instanceof Unfit)) throw err;
        bad.push({ y, x: k, row: e.row + y, name: c.name, text: x, why: err.message, number: c.type === 'number' ? numberIn(x) : null, fix: '' });
        return undefined;
      }
    }));
    const p = { row: e.row, col: e.col, high: t.length, wide: t[0]!.length, cells: t.length * t[0]!.length, values, bad };
    this.paste.set(p);
    if (!bad.length) this.put();
    else this.u().status.set(`Pasted ${count(p.cells)} cells, nothing is written yet`);
  }
  protected mend(b: Bad, fix: Bad['fix']): void {
    this.paste.update((p) => p && { ...p, bad: p.bad.map((x) => (x === b ? { ...x, fix } : x)) });
  }
  protected mendAll(b: Bad): void {
    const fix = b.fix || 'empty';
    this.paste.update((p) => p && { ...p, bad: p.bad.map((x) => (x.name === b.name && (fix === 'number' ? x.number !== null : x.text === b.text) ? { ...x, fix } : x)) });
  }
  protected put(): void {
    const p = this.paste();
    if (!p) return;
    this.paste.set(null);
    const fixed = new Map(p.bad.map((b) => [`${b.y}:${b.x}`, b.fix === 'number' ? b.number : null]));
    setTimeout(() => {
      const g = this.v().grid;
      if (!g) return;
      const more = p.row + p.high - g.count();
      if (more > 0) this.v().edits.add(more);
      setTimeout(() => {
        g.fill({ r0: p.row, c0: p.col, r1: p.row + p.high - 1, c1: p.col + p.wide - 1 }, (r, c) => p.values[r - p.row]![c - p.col] ?? fixed.get(`${r - p.row}:${c - p.col}`) ?? null, 'paste');
        g.focus();
      });
    });
  }

  // ---- menus
  protected key(e: KeyboardEvent): void {
    if ((e.key === 'Delete' || e.key === 'Backspace') && this.v().writes()) {
      const g = this.grid()!;
      g.fill(g.chosen(), () => null, 'emptied cells');
      e.preventDefault();
    } else if (e.ctrlKey && e.key === 'c') void this.copyMany();
  }
  private async copyMany(): Promise<void> {
    const a = this.grid()!.chosen();
    if (a.r1 - a.r0 > 100000) return this.shell.say('More than 100,000 rows: use "Export"');
    const rows = await this.shell.try(() => this.v().rows.read(a.r0, a.r1));
    if (rows) void copyText(rows.map((r) => r.slice(a.c0, a.c1 + 1).map((x) => (x === null ? '' : String(x))).join('\t')).join('\n')).then(() => this.shell.say(`${plural(rows.length, 'row')} copied`));
  }
  protected cellMenu(c: CellAt): void {
    const v = this.v();
    const g = this.grid()!;
    const col = v.cols()[c.col]!;
    const w = v.writes() ? undefined : null;
    const is = (x: Val): Cond => (x === null ? { column: col.name, is: 'blank' } : { column: col.name, is: 'in', values: [x] });
    const word = shown(c.value, col.type, { ...col.look, unit: '' }) || 'nothing';
    const a = g.chosen();
    const far = v.d.links().find((l) => l.text.from[0] === v.table && l.text.from[1] === col.name);
    const sheet = (where: Cond, title: string): unknown => v.u.sheetFrom(v.table, undefined, [{ do: 'filter', where }], title);
    const items: MenuItem[] = [
      { label: 'Edit', note: 'Enter', icon: 'edit', run: w === null ? null : () => g.begin(c.row, c.col) },
      { label: 'Copy', note: 'Ctrl C', icon: 'copy', run: () => document.execCommand('copy') },
      { label: 'Paste', note: 'Ctrl V', icon: 'into', run: w === null ? null : () => void navigator.clipboard.readText().then((text) => text && this.take2({ text, row: a.r0, col: a.c0 })).catch(() => this.shell.say('Use Ctrl V: the browser does not give the clipboard to a menu')) },
      { label: 'Fill down', note: a.r1 > a.r0 ? `to row ${a.r1 + 1}` : '', icon: 'folderin', run: w === null || a.r1 === a.r0 ? null : () => g.fill(a, (_, k) => g.value(a.r0, k), 'fill down') },
      { label: 'Empty this cell', note: 'Del', icon: 'cross', run: w === null ? null : () => g.fill(a, () => null, 'emptied cells') },
      { label: `Only rows with ${word}`, icon: 'filter', line: true, run: () => sheet(is(c.value), `${v.table}, ${col.name} ${word}`) },
      { label: `Without ${word}`, run: () => sheet(c.value === null ? { column: col.name, is: 'not_blank' } : { column: col.name, is: 'not_in', values: [c.value] }, `${v.table} without ${word}`) },
      { label: 'Where from?', icon: 'query', line: true, run: () => void ask(this.shell, `${col.name}, row ${c.row + 1}`, [`${v.table}.${col.name} in ${v.d.name}`, `Exact value: ${c.value === null ? 'empty' : typeof c.value === 'object' ? JSON.stringify(c.value) : String(c.value)}`, `Kind: ${SIGN[col.type]}`], [['Close', true]]) },
      { label: 'Old values of this cell', icon: 'clock', run: () => void v.u.versions()?.all() },
      ...(far && c.value !== null ? [{ label: `Open ${far.text.to[0]}, row ${word}`, icon: 'link' as const, run: () => void v.u.sheetFrom(far.text.to[0], undefined, [{ do: 'filter', where: { column: far.text.to[1], is: 'in', values: [c.value] } }], `${far.text.to[0]} ${word}`) }] : []),
      ...(c.value !== null && ['any', 'object'].includes(col.type) ? [{ label: 'Look into it', icon: 'open' as const, run: () => v.u.cell(v.table, col.name, c.row) }] : []),
      { label: 'New row at the end', icon: 'add-row', line: true, run: w === null ? null : () => v.addRow() },
      { label: a.r1 > a.r0 ? 'Delete these rows' : 'Delete this row', icon: 'delete-row', care: true, run: w === null ? null : () => v.deleteRows() },
    ];
    const b = c.event instanceof MouseEvent ? c.event : (document.activeElement?.getBoundingClientRect() ?? new DOMRect());
    this.shell.menu(b instanceof MouseEvent ? b : { clientX: b.x + 200, clientY: b.y + 80 }, items);
  }
  protected columnMenu(e: { readonly col: number; readonly event: MouseEvent }): void {
    this.columnOf(e.event, this.v().cols()[e.col]!.name);
  }
  protected columnOf(event: MouseEvent, name: string): void {
    const v = this.v();
    const c = v.rows.columns().find((x) => x.name === name)!;
    const n = c.type === 'number';
    const time = c.type.startsWith('date');
    const sheet = (first: string, extra: Record<string, unknown>): unknown => v.u.sheetFrom(v.table, undefined, [{ do: first, ...extra }]);
    this.shell.menu(event, [
      { label: n ? 'Smallest first' : time ? 'Oldest first' : 'A to Z', icon: 'sort', run: () => sheet('sort', { by: [{ column: name }] }) },
      { label: n ? 'Largest first' : time ? 'Newest first' : 'Z to A', run: () => sheet('sort', { by: [{ column: name, desc: true }] }) },
      { label: n ? 'How numbers look' : 'How it looks', note: n ? shown(1234, 'number', v.d.look(v.table, name)) : '', icon: 'gear', line: true, run: () => this.look(name) },
      { label: 'Colours', icon: 'colours', run: () => v.u.sheetFrom(v.table, 'mark') },
      { label: 'Filter', icon: 'filter', line: true, run: () => v.u.sheetFrom(v.table, 'filter') },
      { label: 'Group by', icon: 'group', run: () => sheet('group', { by: [name], values: [{ do: 'count', name: 'Rows' }] }) },
      { label: 'Sum, mean and more', icon: 'sum', run: n ? () => void this.sums(name) : null, why: 'Only numbers can be added up' },
      { label: 'Show as chart', icon: 'chart', run: () => void this.shell.window(ChartFrom, { u: v.u, table: v.table, steps: [], columns: [name] }) },
      { label: 'Check this column', icon: 'check', run: () => v.u.check(v.table) },
      { label: 'Rename', icon: 'input', line: true, run: v.writes() ? () => void this.alter('rename', c) : null },
      { label: 'Change the type', note: SIGN[c.type], icon: 'refresh', run: v.writes() ? () => void this.alter('type', c) : null },
      { label: 'Insert a column beside', icon: 'addcol', run: v.writes() ? () => void this.alter('add', c) : null },
      { label: 'New column by a formula', icon: 'sigma', run: () => v.u.formula(v.table) },
      { label: 'Hide', icon: 'not-shown', run: () => sheet('hide', { columns: [name] }) },
      { label: 'Delete', icon: 'trash', care: true, line: true, run: v.writes() ? () => void this.alter('drop', c) : null },
    ]);
  }
  private async sums(name: string): Promise<void> {
    const v = this.v();
    const does = [['sum', 'Sum'], ['average', 'Mean'], ['median', 'Median'], ['min', 'Smallest'], ['max', 'Largest'], ['stdev', 'Spread'], ['count_values', 'Numbers'], ['count_unique', 'Different']] as const;
    const g = await this.shell.try(() => v.d.rowsOf(v.table, [{ do: 'group', by: [], values: does.map(([k]) => ({ column: name, do: k, name: k })) }], { count: 1 }));
    if (!g) return;
    const look = v.d.look(v.table, name);
    const a = await ask(this.shell, name, does.map(([k, w], n) => `${w}: ${shown(g.rows[0]?.[n], 'number', k.startsWith('count') ? {} : { places: 2, ...look })}`), [['Keep the sum as a summary'], ['Close', true]]);
    if (a === 0) v.u.editSummary(0, v.table, `=SUM([${name}])`);
  }
  /** The table itself changes. The pages that name the column are told in the same go. */
  private async alter(what: 'rename' | 'type' | 'add' | 'drop', c: Column): Promise<void> {
    const v = this.v();
    if (v.dirty()) return this.shell.say('Save or undo the changed cells first');
    let q: Record<string, unknown> = { column: c.name };
    if (what === 'rename') {
      const to = await askText(this.shell, { title: `Rename ${c.name}`, word: 'New name', value: c.name, note: 'Sheets, pages and formulas follow.', button: 'Rename' });
      if (!to || to === c.name) return;
      q = { ...q, to };
    } else if (what === 'drop') {
      if ((await ask(this.shell, `Delete the column ${c.name}?`, [`All ${plural(v.rows.total(), 'value')} of it go. A version keeps them, when there is one.`], [['Delete it'], ['Keep it', true]])) !== 0) return;
    } else {
      const name = what === 'add' ? await askText(this.shell, { title: 'New column', word: 'Name', button: 'Next' }) : c.name;
      if (!name) return;
      const kinds: readonly Cls[] = ['number', 'text', 'date', 'logical'];
      const k = await ask(this.shell, what === 'add' ? `What is ${name}?` : `What should ${name} be?`, what === 'add' ? [] : ['A value that does not fit stops the change; nothing is lost in silence.'], kinds.map((x) => [SIGN[x]] as const));
      if (k < 0 || !kinds[k]) return;
      q = what === 'add' ? { column: name, after: c.name, type: kinds[k] } : { ...q, type: kinds[k] };
    }
    const done = await this.shell.try(() => v.d.ask({ do: 'column', what, table: v.table, ...q }).then(() => v.d.load()).then(() => true));
    if (!done) return;
    await v.rows.again();
    this.columns.reload();
    this.u().status.set(what === 'drop' ? `${c.name} is deleted` : 'The table is changed');
  }
  protected look(name: string): void {
    const v = this.v();
    v.trial.set(v.d.look(v.table, name));
    v.looks.set(name);
    v.view.set('Rows');
    this.shell.right.set(true);
    this.u().status.set(`The look of ${name}, the values stay as they are`);
  }

  // ---- the other views
  protected readonly columns = resource({
    params: () => (this.v().view() === 'Columns' ? this.v().rows.columns() : undefined),
    loader: async ({ params, abortSignal }): Promise<readonly Facts2[]> => {
      const steps = [{ do: 'group', by: [], values: [{ do: 'count', name: 'n' }, ...params.flatMap((c) => ['count_values', 'count_unique', 'min', 'max'].map((k) => ({ column: c.name, do: k, name: `${k} ${c.name}` })))] }];
      const r = (await this.v().d.rowsOf(this.v().table, steps, { count: 1, stop: abortSignal })).rows[0] ?? [];
      return params.map((c, k) => ({ ...c, empty: asNumber(r[0]) - asNumber(r[1 + 4 * k]), different: asNumber(r[2 + 4 * k]), least: r[3 + 4 * k] ?? null, most: r[4 + 4 * k] ?? null }));
    },
  });
  protected readonly colCols = computed<readonly Col<Facts2>[]>(() => {
    const [d, t] = [this.v().d, this.v().table];
    return [
      { title: 'Name', text: (c) => c.name },
      { title: 'Kind', text: (c) => SIGN[c.type], look: 'mut' },
      { title: 'Looks like', text: (c) => (c.type === 'number' ? shown(1234, 'number', d.look(t, c.name)) : ''), look: 'mut' },
      { title: 'Different', text: (c) => count(c.different), look: 'num', right: true },
      { title: 'Empty', text: (c) => count(c.empty), look: 'num', right: true },
      { title: 'Smallest', text: (c) => shown(c.least, c.type, d.look(t, c.name)), look: 'mono' },
      { title: 'Largest', text: (c) => shown(c.most, c.type, d.look(t, c.name)), look: 'mono' },
    ];
  });
  protected readonly rules = computed(() => {
    const v = this.v();
    const key = v.d.key(v.table);
    return [['A row is unique by', key.length ? key.join(', ') : 'nothing was said'] as const, ...v.d.links().filter((l) => l.text.from[0] === v.table).map((l) => [`${l.text.from[1]} belongs to`, `${l.text.to[0]}.${l.text.to[1]}`] as const)];
  });
  protected async key2(): Promise<void> {
    const v = this.v();
    const names = v.rows.columns().map((c) => c.name);
    const t = await askText(this.shell, { title: 'What makes a row unique?', word: 'Columns', value: v.d.key(v.table).join(', '), note: `One or more of ${names.join(', ')}, with commas. Changes then find their row even when others were put before it.`, button: 'Keep it' });
    if (t === undefined) return;
    const key = t.split(',').map((x) => x.trim()).filter(Boolean);
    const wrong = key.find((k) => !names.includes(k));
    if (wrong) return this.shell.say(`There is no column ${wrong}`);
    await this.tableText({ key }, 'The rule is kept');
  }
  private async tableText(more: object, said: string): Promise<void> {
    await saveTable(this.v(), more, said);
  }
  protected readonly storage = computed(() => {
    const t = this.v().of();
    return t ? [['Rows', count(t.rows)], ['Columns', String(t.columns.length)], ['Room in the file', size(t.bytes)], ['For each row', t.rows ? `${(t.bytes / t.rows).toFixed(1)} bytes` : ''], ['File', this.v().d.name], ['Kind of file', this.v().d.facts()?.database ? 'a database' : 'a plain file']] as const : [];
  });
  protected readonly sheets = computed(() => this.v().d.sheets().filter((s) => s.text.table === this.v().table));
  protected readonly sheetCols: readonly Col<Obj<'sheet'>>[] = [{ title: 'Name', text: (o) => o.text.title ?? o.name }, { title: 'Steps', text: (o) => count(o.text.steps?.length ?? 0), look: 'num', right: true, width: 90 }, { title: 'About', text: (o) => o.text.about ?? '', look: 'mut', grow: 3 }];
}
interface Bad {
  readonly y: number;
  readonly x: number;
  readonly row: number;
  readonly name: string;
  readonly text: string;
  readonly why: string;
  readonly number: number | null;
  readonly fix: '' | 'empty' | 'number';
}
/** What the pages know of a table is kept beside it, never in it. */
async function saveTable(v: TableDraft, more: object, said: string): Promise<boolean> {
  const o = v.d.tableObj(v.table);
  const columns = v.rows.columns().map((c) => [c.name, c.type] as const);
  return !!(await v.u.keep([{ number: o?.number ?? 0, kind: 'table', name: v.table, text: { ...(o?.text ?? {}), columns, ...more } }], said));
}

const KINDS = [['number', 'Number'], ['money', 'Money'], ['percent', 'Per cent'], ['date', 'Date'], ['text', 'Text as it is']] as const;
/** The right pane of a table: how one column looks. */
@Component({
  selector: 'd-table-side',
  imports: [Seg, Tick, Pick],
  template: `
    @let k = trial();
    @let c = column();
    @if (c?.type === 'number') {
      <section class="part"><h3>Kind</h3><v-pick name="Kind" [of]="kinds" [value]="kind()" (valueChange)="turn($event)" /></section>
      <section class="part">
        <h3>Unit</h3>
        <input #u class="field" aria-label="Unit" [value]="k.before ?? k.unit ?? ''" (input)="unit(u.value, !!k.before)" />
        <v-seg name="Place of the unit" [of]="[[true, 'before'], [false, 'after']]" [value]="!!k.before" (valueChange)="unit(k.before ?? k.unit ?? '', $event)" />
      </section>
      <section class="part"><h3>Places</h3><v-seg name="Places" [width]="44" [of]="[[0, '0'], [1, '1'], [2, '2'], [3, '3'], [-1, 'all']]" [value]="k.places ?? -1" (valueChange)="set({ places: $event < 0 ? undefined : $event })" /></section>
      <section class="part"><h3>Thousands</h3><v-seg name="Thousands" [of]="[[true, '1,234'], [false, '1234']]" [value]="k.thousands !== false" (valueChange)="set({ thousands: $event })" /></section>
    } @else if (c?.type === 'date' || c?.type === 'datetime') {
      <section class="part"><h3>Shown as</h3><v-pick name="Shown as" [of]="dates" [value]="k.date ?? 'day'" (valueChange)="set({ date: $event })" /></section>
    }
    <section class="part"><v-tick [value]="!!k.empty" (valueChange)="set({ empty: $event ? 'none' : undefined })">Empty cells say "none"</v-tick></section>
    @if (c?.type === 'number') {
      <section class="part">
        <h3>Examples</h3>
        <dl class="kv">
          @for (e of [8.98, 1234.5, -3]; track e) {
            <dt class="mono">{{ e }}</dt><dd class="num">{{ say(e) }}</dd>
          }
        </dl>
      </section>
    }
    <section class="part"><button type="button" class="btn" (click)="v().looks.set('')">Cancel</button><button type="button" class="btn main" (click)="done()">Done</button></section>
  `,
})
export class TableSide {
  readonly v = input.required<TableDraft>();
  protected readonly kinds = KINDS.slice(0, 3);
  protected readonly dates = [['day', '2026-03-17'], ['month', 'March 2026'], ['quarter', '2026 Q1'], ['year', '2026'], ['time', '14:30']] as const;
  protected readonly trial = computed(() => this.v().trial());
  protected readonly column = computed(() => this.v().rows.columns().find((c) => c.name === this.v().looks()));
  protected readonly kind = computed(() => (this.trial().percent ? 'percent' : this.trial().unit || this.trial().before ? 'money' : 'number'));
  protected set(o: Partial<Look>): void {
    this.v().trial.update((t) => JSON.parse(JSON.stringify({ ...t, ...o })) as Look);
  }
  protected turn(k: string): void {
    if (k === 'percent') this.set({ percent: true, unit: undefined, before: undefined, places: 0 });
    else if (k === 'money') this.set({ percent: undefined, unit: this.trial().unit ?? 'EUR', places: 2 });
    else this.set({ percent: undefined, unit: undefined, before: undefined });
  }
  protected unit(text: string, before: boolean): void {
    this.set(before ? { before: text || undefined, unit: undefined } : { unit: text || undefined, before: undefined });
  }
  protected say(n: number): string {
    return shown(n, 'number', this.trial());
  }
  protected async done(): Promise<void> {
    const v = this.v();
    const look = { ...(v.d.tableObj(v.table)?.text.look ?? {}), [v.looks()]: v.trial() };
    if (await saveTable(v, { look }, `The look of ${v.looks()} is kept`)) v.looks.set('');
  }
}
