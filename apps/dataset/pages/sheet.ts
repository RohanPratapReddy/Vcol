import { Component, computed, effect, inject, input, signal, untracked, viewChild } from '@angular/core';
import { count, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { askText } from '../../../packages/common/ui/ask';
import { Icon } from '../../../packages/common/ui/icon';
import { Draft } from '../draft';
import { CellAt, Grid, GridCol } from '../grid';
import { Column, Cond, Dataset, SheetOf, Step, measureLook } from '../model';
import type { Measure } from '../model';
import { Rows } from '../rows';
import type { DatasetUse } from '../spreadsheet';
import { STEPS, makes, stepKind, stepWord, unready } from '../steps';
import { Look, shown } from '../values';
import { ChartFrom } from './chart-from';
import { StepForm } from './step-form';
import { StepPicker } from './step-picker';

/** Colours stand among the steps for people, and in `formats` for the engine. */
const isMark = (s: Step): boolean => s.do === 'mark';

/** A sheet that is open: a table and the steps that are done to it. */
export class SheetDraft extends Draft<SheetOf> {
  readonly rows: Rows;
  /** The chosen step, from 0; -1: the whole sheet. */
  readonly at = signal(-1);
  readonly edits = signal(false);
  readonly number = signal(0);
  /** Rows after each step, null: it does not work. */
  readonly counts = signal<readonly (number | null)[]>([]);
  readonly first = signal(0);
  readonly bad = signal<{ readonly at: number; readonly why: string } | null>(null);
  private round = 0;
  constructor(
    readonly u: DatasetUse,
    readonly d: Dataset,
    number: number,
    readonly name: string,
    text: SheetOf,
  ) {
    super(text, !number);
    this.number.set(number);
    this.rows = new Rows(d);
  }
  readonly steps = computed(() => this.text().steps ?? []);
  readonly title = computed(() => this.text().title ?? this.name);
  readonly sideTitle = computed(() => (this.edits() && this.steps()[this.at()] ? `Step ${this.at() + 1}: ${stepKind(this.steps()[this.at()]!)?.word.toLowerCase() ?? ''}` : 'Steps'));
  /** What the rows show: up to the chosen step while it is looked at. */
  readonly seen = computed(() => (this.at() < 0 ? this.steps() : this.steps().slice(0, this.at() + 1)).filter((s) => !s.off && !unready(s) && !isMark(s)));
  readonly cols = computed<readonly GridCol[]>(() => {
    const t = this.text().table;
    const own = new Set(this.d.table(t)?.columns.map((c) => c.name));
    const values = new Map<string, Measure>();
    for (const s of this.seen()) if (['group', 'pivot', 'totals'].includes(s.do)) for (const m of (s['values'] ?? []) as Measure[]) values.set(m.name ?? ('summary' in m ? (this.d.object('summary', m.summary)?.name ?? '') : ''), m);
    return this.rows.columns().map((c) => {
      const m = values.get(c.name);
      const look: Look = this.text().look?.[c.name] ?? (m ? measureLook(this.d, t, m) : this.d.look(t, c.name));
      const far = own.has(c.name) ? null : this.d.reached(t).find((r) => r.table.columns.some((x) => x.name === c.name));
      return { ...c, look, fixed: true, note: look.unit?.trim() ?? (far && !m ? `from ${far.table.name}` : '') };
    });
  });
  /** Runs what is there, and counts the rows after each step. */
  async run(): Promise<void> {
    const round = ++this.round;
    const { table, formats } = this.text();
    const steps = this.steps();

    void this.rows.set(table, this.seen(), formats ?? []);
    this.first.set(this.d.table(table)?.rows ?? 0);
    const out: (number | null)[] = [];
    let bad: { at: number; why: string } | null = null;
    for (let k = 0; k < steps.length; k++) {
      const s = steps[k]!;
      if (s.off || isMark(s) || unready(s) || bad) out.push(bad ? null : (out.at(-1) ?? this.first()));
      else {
        try {
          const g = await this.d.rowsOf(table, steps.slice(0, k + 1).filter((x) => !x.off && !isMark(x) && !unready(x)), { start: 0, count: 1, total: true });
          out.push(g.total ?? 0);
        } catch (e) {
          bad = { at: k, why: e instanceof Error ? e.message : String(e) };
          out.push(null);
        }
      }
      if (round !== this.round) return;
    }
    this.counts.set(out);
    this.bad.set(bad);
    if (bad) {
      this.u.status.set(`${this.title()}: step ${bad.at + 1} does not work`);
      void this.rows.set(table, steps.slice(0, bad.at).filter((x) => !x.off && !isMark(x) && !unready(x)));
    } else this.u.status.set(this.at() >= 0 ? `Looking at step ${this.at() + 1} of ${steps.length}` : `${this.title()}: ${plural(steps.length, 'step')}`);
  }
  put(word: string, steps: readonly Step[], more: Partial<SheetOf> = {}): void {
    // all columns: they are left out, an empty list means none
    const all = steps.map((s): Step => {
      if (s.do !== 'unique' || (s['columns'] as readonly string[] | undefined)?.length) return s;
      const { columns: _, ...rest } = s as Step & { readonly columns?: unknown };
      return rest;
    });
    this.set(word, { ...this.text(), ...more, steps: all });
  }
  /** Columns that are there before a step. */
  private before(k: number): Promise<readonly Column[]> {
    return this.d.rowsOf(this.text().table, this.steps().slice(0, k).filter((x) => !x.off && !isMark(x) && !unready(x)), { start: 0, count: 1 }).then((g) => g.columns).catch(() => this.d.table(this.text().table)?.columns ?? []);
  }
  add(what: string): void {
    const k = STEPS.find((s) => s.do === what);
    if (!k) return;
    if (what === 'mark') {
      this.at.set(this.steps().length);
      if (!this.steps().some(isMark)) this.put('colours', [...this.steps(), { do: 'mark' }]);
      else this.at.set(this.steps().findIndex(isMark));
      this.edits.set(true);
      return;
    }
    void this.before(this.steps().length).then((columns) => {
      this.put(k.word.toLowerCase(), [...this.steps(), k.first(this.d, columns.map((c) => c.name), columns.filter((c) => c.type === 'number').map((c) => c.name))]);
      this.at.set(this.steps().length - 1);
      this.edits.set(true);
    });
  }
  change(k: number, s: Step): void {
    this.put(stepKind(s)?.word.toLowerCase() ?? 'step', this.steps().map((x, i) => (i === k ? s : x)));
  }
  move(k: number, by: number): void {
    const to = k + by;
    if (to < 0 || to >= this.steps().length) return;
    const l = [...this.steps()];
    const [s] = l.splice(k, 1);
    l.splice(to, 0, s!);
    this.put(`step ${k + 1} moved`, l);
    this.at.set(to);
  }
  drop(k: number): void {
    const s = this.steps()[k];
    this.put('step deleted', this.steps().filter((_, i) => i !== k), s && isMark(s) ? { formats: [] } : {});
    this.at.set(-1);
    this.edits.set(false);
  }
  chart(): void {
    const g = this.rows.columns();
    void this.u.shell.window(ChartFrom, { u: this.u, table: this.text().table, steps: this.seen(), columns: g.slice(0, 2).map((c) => c.name), ...(this.number() ? { sheet: this.number() } : {}) });
  }
  async save(): Promise<boolean> {
    let title = this.title();
    if (!this.number()) {
      const t = await askText(this.u.shell, { title: 'Save sheet', word: 'Name', value: title, button: 'Save sheet' });
      if (!t) return false;
      title = t;
    }
    // the word "mark" is only for people
    const text = { ...this.text(), title, steps: this.steps().filter((s) => !isMark(s)) };
    const n = await this.u.keep([{ number: this.number(), kind: 'sheet', name: this.number() ? this.name : title, text }], `${title} is saved`);
    if (!n) return false;
    this.number.set(n[0]!);
    this.settled({ ...text, steps: this.steps() });
    this.page?.title.set(title);
    return true;
  }
  async saveAs(): Promise<void> {
    const t = await askText(this.u.shell, { title: 'Save as a new sheet', word: 'Name', value: `${this.title()} 2`, button: 'Save' });
    if (!t) return;
    const n = await this.u.keep([{ number: 0, kind: 'sheet', name: t, text: { ...this.text(), title: t, steps: this.steps().filter((s) => !isMark(s)) } }], `${t} is saved`);
    const o = n ? this.d.object('sheet', n[0]!) : null;
    if (o) this.u.show(o);
  }
}

@Component({
  selector: 'd-sheet',
  imports: [Grid, Icon],
  template: `
    @if (v().bad(); as b) {
      <div class="note line"><b>Step {{ b.at + 1 }}: {{ b.why }}</b><span>You see the rows after step {{ b.at }}.</span><button type="button" class="link end" (click)="v().undo()">Undo the last change</button></div>
    } @else if (v().at() >= 0 && !v().edits() && v().at() < v().steps().length - 1) {
      <div class="note line"><b>You see the rows after step {{ v().at() + 1 }}.</b><span>Later steps are not shown now.</span><button type="button" class="link end" (click)="v().at.set(-1)">Show the whole sheet</button></div>
    }
    @if (v().rows.wrong() && !v().bad()) {
      <div class="note">{{ v().rows.wrong() }}</div>
    }
    <d-grid #g [name]="v().title()" [rows]="v().rows" [cols]="v().cols()" (colMenu)="columnMenu($event)" (cellMenu)="cellMenu($event)" />
    @if (v().rows.totals()?.length) {
      <div class="foot">
        @for (t of v().rows.totals()!; track $index) {
          <span><span class="mut">{{ t.name }}</span>&ngsp;<b class="num">{{ say(t) }}</b></span>
        }
      </div>
    }
    <div class="foot">
      <span class="said">Rows {{ count(g.span()[0]) }} to {{ count(g.span()[1]) }} of {{ count(g.count()) }}</span>
      <button type="button" class="sq" aria-label="Page before" (click)="g.page(-1)"><v-icon name="page-before" /></button>
      <button type="button" class="sq" aria-label="Page after" (click)="g.page(1)"><v-icon name="page-after" /></button>
      <b class="end">{{ count(g.count()) }} of {{ plural(v().first(), 'row') }}</b>
    </div>
  `,
})
export class SheetPage {
  readonly u = input.required<DatasetUse>();
  readonly v = input.required<SheetDraft>();
  private readonly shell = inject(Shell);
  protected readonly grid = viewChild(Grid);
  protected readonly count = count;
  protected readonly plural = plural;
  constructor() {
    let wait = 0;
    effect(() => {
      const v = this.v();
      v.text();
      v.at();
      v.d.state();
      v.d.parameters();
      clearTimeout(wait);
      // typing in a form does not ask the engine for each letter
      wait = window.setTimeout(() => untracked(() => void v.run()), v.edits() ? 250 : 0);
    });
  }
  protected say(t: { readonly name: string; readonly column: string | null; readonly value: Parameters<typeof shown>[0] }): string {
    return shown(t.value, undefined, t.column ? this.v().d.look(this.v().text().table, t.column) : { places: 2 });
  }
  private step(s: Step): void {
    const v = this.v();
    v.put(stepKind(s)?.word.toLowerCase() ?? 'step', [...v.steps(), s]);
    v.at.set(-1);
  }
  protected cellMenu(c: CellAt): void {
    const col = this.v().cols()[c.col]!;
    const word = shown(c.value, col.type, { ...col.look, unit: '' }) || 'nothing';
    const only: Cond = c.value === null ? { column: col.name, is: 'blank' } : { column: col.name, is: 'in', values: [c.value] };
    const not: Cond = c.value === null ? { column: col.name, is: 'not_blank' } : { column: col.name, is: 'not_in', values: [c.value] };
    const b = c.event instanceof MouseEvent ? c.event : { clientX: 400, clientY: 300 };
    this.shell.menu(b, [
      { label: 'Copy', note: 'Ctrl C', icon: 'copy', run: () => document.execCommand('copy') },
      { label: `Only rows with ${word}`, icon: 'filter', line: true, run: () => this.step({ do: 'filter', where: only }) },
      { label: `Without ${word}`, run: () => this.step({ do: 'filter', where: not }) },
    ]);
  }
  protected columnMenu(e: { readonly col: number; readonly event: MouseEvent }): void {
    const c = this.v().cols()[e.col]!;
    const n = c.type === 'number';
    this.shell.menu(e.event, [
      { label: n ? 'Smallest first' : 'A to Z', icon: 'sort', run: () => this.step({ do: 'sort', by: [{ column: c.name }] }) },
      { label: n ? 'Largest first' : 'Z to A', run: () => this.step({ do: 'sort', by: [{ column: c.name, desc: true }] }) },
      { label: 'Filter', icon: 'filter', line: true, run: () => this.v().add('filter') },
      { label: 'Group by', icon: 'group', run: () => this.step({ do: 'group', by: [c.name], values: [{ do: 'count', name: 'Rows' }] }) },
      { label: 'Colours', icon: 'colours', run: () => this.v().add('mark') },
      { label: 'Show as chart', icon: 'chart', run: () => void this.shell.window(ChartFrom, { u: this.u(), table: this.v().text().table, steps: this.v().seen(), columns: [c.name] }) },
      { label: 'Rename in this sheet', icon: 'input', line: true, run: () => void askText(this.shell, { title: `Rename ${c.name}`, value: c.name, note: 'Only in this sheet.', button: 'Rename' }).then((to) => to && to !== c.name && this.step({ do: 'rename', names: { [c.name]: to } })) },
      { label: 'Hide', icon: 'not-shown', run: () => this.step({ do: 'hide', columns: [c.name] }) },
    ]);
  }
}

@Component({
  selector: 'd-steps',
  imports: [Icon, StepForm],
  template: `
    @let s = v().steps()[v().at()];
    @if (v().edits() && s) {
      <d-step-form [v]="v()" [step]="s" [at]="v().at()" />
      <div class="part"><button type="button" class="btn" (click)="cancel()">Cancel</button><button type="button" class="btn main" [disabled]="!!unready(s)" (click)="done()">Done</button></div>
      @if (unready(s); as w) {
        <p class="part small">Still to say: {{ w }}</p>
      }
    } @else {
      <div class="steps">
        <button type="button" class="stepline" (click)="v().at.set(-1)"><span class="no">1</span><span class="cut">All rows of {{ v().text().table }}</span><span class="num">{{ count(v().first()) }}</span></button>
        @for (x of v().steps(); track $index; let k = $index) {
          <button type="button" class="stepline" [class.now]="k === v().at()" [class.off]="x.off" (click)="v().at.set(k)" (dblclick)="edit(k)" (keydown)="key($event, k)">
            <span class="no">{{ k + 2 }}</span><span class="cut" [title]="word(x)">{{ word(x) }}</span>
            <span class="num">{{ x.do === 'mark' ? '' : v().counts()[k] === null ? '?' : v().counts()[k] === undefined ? '' : count(v().counts()[k]!) }}</span>
          </button>
          @if (v().bad()?.at === k) {
            <div class="steppart">
              <p class="amb">{{ v().bad()!.why }}</p>
              <p class="small">Nothing is lost. Choose one:</p>
              @if (later(k); as l) {
                <button type="button" class="link" (click)="v().move(l.at, k - l.at)">Put {{ l.name }} before it</button><br />
              }
              <button type="button" class="link" (click)="edit(k)">Change step {{ k + 2 }}</button><br />
              <button type="button" class="link" (click)="off(k, x)">Switch step {{ k + 2 }} off</button>
            </div>
          } @else if (k === v().at()) {
            <div class="steppart line">
              <button type="button" class="link" (click)="edit(k)">Change</button>
              <button type="button" class="link" (click)="off(k, x)">{{ x.off ? 'Switch on' : 'Switch off' }}</button>
              <button type="button" class="link" (click)="v().drop(k)">Delete</button>
              <button type="button" class="link" [disabled]="k === 0" (click)="v().move(k, -1)">Move up</button>
              <button type="button" class="link" [disabled]="k === v().steps().length - 1" (click)="v().move(k, 1)">Move down</button>
            </div>
          }
        }
        <button type="button" class="stepline" (click)="add()"><v-icon name="add" /><b>Add a step</b></button>
      </div>
      <section class="part">
        <p class="small">Numbers on the right: rows after each step.</p>
        <p class="small">The table {{ v().text().table }} is never changed by a sheet.</p>
        <button type="button" class="link" (click)="v().u.sql(v().text().table, v().seen())">Show as SQL</button>
      </section>
      <section class="part"><button type="button" class="btn" (click)="v().saveAs()">Save as</button><button type="button" class="btn main" [disabled]="!v().dirty()" (click)="v().save()">Save sheet</button></section>
    }
  `,
})
export class StepsSide {
  readonly v = input.required<SheetDraft>();
  private readonly shell = inject(Shell);
  protected readonly count = count;
  protected readonly unready = unready;
  private before = '';
  protected word(s: Step): string {
    return s.do === 'mark' ? `Colours: ${plural(this.v().text().formats?.length ?? 0, 'rule')}` : stepWord(this.v().d, s);
  }
  protected edit(k: number): void {
    this.before = JSON.stringify(this.v().text());
    this.v().at.set(k);
    this.v().edits.set(true);
  }
  protected off(k: number, s: Step): void {
    const { off, ...rest } = s;
    this.v().change(k, off ? (rest as Step) : { ...s, off: true });
  }
  /** A later step that makes what this one misses. */
  protected later(k: number): { readonly at: number; readonly name: string } | null {
    const why = this.v().bad()?.why ?? '';
    for (let i = k + 1; i < this.v().steps().length; i++) for (const n of makes(this.v().steps()[i]!)) if (n && why.toLowerCase().includes(n.toLowerCase())) return { at: i, name: n };
    return null;
  }
  protected async add(): Promise<void> {
    this.before = JSON.stringify(this.v().text());
    const what = await this.shell.window<string>(StepPicker, {});
    if (what) this.v().add(what);
  }
  protected cancel(): void {
    const v = this.v();
    if (this.before) v.set('back', JSON.parse(this.before) as SheetOf);
    else if (unready(v.steps()[v.at()]!)) v.drop(v.at());
    this.before = '';
    v.edits.set(false);
    v.at.set(-1);
  }
  protected done(): void {
    this.before = '';
    this.v().edits.set(false);
    this.v().at.set(-1);
  }
  protected key(e: KeyboardEvent, k: number): void {
    if (e.altKey && (e.key === 'ArrowUp' || e.key === 'ArrowDown')) this.v().move(k, e.key === 'ArrowUp' ? -1 : 1);
    else if (e.key === 'Delete') this.v().drop(k);
    else if (e.key === 'F2') this.edit(k);
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
