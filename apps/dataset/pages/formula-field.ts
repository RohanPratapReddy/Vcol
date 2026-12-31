import { Component, ElementRef, booleanAttribute, computed, effect, inject, input, model, output, resource, signal, viewChild } from '@angular/core';
import { Shell } from '../../../packages/common/frame/shell';
import { Dataset, Fn, Step } from '../model';
import { SIGN } from '../values';
import { Functions } from './functions';

interface Offer {
  readonly put: string;
  readonly look: string;
  readonly note: string;
}
/** A mistake in a formula, with what may have been meant. */
export interface Mistake {
  readonly why: string;
  readonly at: number | null;
  readonly was: string;
  readonly perhaps: string;
}
/** How far two words lie apart: one letter more, less, other or changed over counts one. */
function apart(a: string, b: string): number {
  const d = Array.from({ length: a.length + 1 }, (_, i) => Array.from({ length: b.length + 1 }, (_, j) => i || j ? (i && j ? 0 : i + j) : 0));
  for (let i = 1; i <= a.length; i++) for (let j = 1; j <= b.length; j++) {
    d[i]![j] = Math.min(d[i - 1]![j]! + 1, d[i]![j - 1]! + 1, d[i - 1]![j - 1]! + (a[i - 1] === b[j - 1] ? 0 : 1));
    if (i > 1 && j > 1 && a[i - 1] === b[j - 2] && a[i - 2] === b[j - 1]) d[i]![j] = Math.min(d[i]![j]!, d[i - 2]![j - 2]! + 1);
  }
  return d[a.length]![b.length]!;
}
export function nearest(word: string, of: readonly string[]): string {
  const w = word.toLowerCase();
  let best = '';
  let far = Math.max(1, Math.floor(w.length / 3)) + 1;
  for (const x of of) {
    const k = apart(w, x.toLowerCase());
    if (k < far) (far = k), (best = x);
  }
  return best;
}
/** A name that nobody knows: the engine stops at the first one, people want to see all. */
export function mistakes(d: Dataset, formula: string, columns: readonly string[], said: { readonly error?: string; readonly at?: number | null }): readonly Mistake[] {
  const fns = d.catalog()?.functions.map((f) => f.name) ?? [];
  const known = new Set([...fns, ...columns, ...d.tables().map((t) => t.name), ...d.summaries().map((s) => s.name), ...d.inputs().map((s) => s.name), 'true', 'false'].map((x) => x.toLowerCase()));
  const out: Mistake[] = [];
  for (const m of formula.matchAll(/"(?:[^"]|"")*"|\[@?([^\]]+)\]|([\p{L}_][\p{L}\p{N}_.]*)(\s*\()?/gu)) {
    const [, col, name, call] = m;
    if (col && !columns.some((c) => c.toLowerCase() === col.toLowerCase()) && !d.tables().some((t) => t.columns.some((c) => c.name.toLowerCase() === col.toLowerCase()))) out.push({ why: `There is no column ${col}, at place ${m.index + 1}.`, at: m.index, was: col, perhaps: nearest(col, columns) });
    else if (name && !known.has(name.toLowerCase())) out.push({ why: `There is no ${call ? 'function' : 'name'} ${name}, at place ${m.index + 1}.`, at: m.index, was: name, perhaps: call ? nearest(name, fns) : nearest(name, [...d.summaries(), ...d.inputs()].map((x) => x.name)) });
  }
  return out.length ? out : [{ why: said.error ?? 'It cannot be worked out', at: said.at ?? null, was: '', perhaps: '' }];
}

/** The line for a formula: offers names while one types, says what it gives or what is wrong. */
@Component({
  selector: 'd-formula-field',
  host: { class: 'anchor', '[style]': '\'display: block\'' },
  template: `
    <div class="line">
      <button type="button" class="btn" [style]="'min-width: 40px'" title="All functions" (click)="functions()"><b class="pur">( )</b></button>
      <input #box class="field formula" [style]="'width: 100%'" spellcheck="false" autocomplete="off" aria-label="Formula" [value]="value()" [attr.aria-invalid]="checked.value()?.ok === false" (input)="typed(box.value)" (keydown)="key($event)" (blur)="shut()" />
    </div>
    @if (offers().length) {
      <div class="menu" [style]="'position: absolute; z-index: 9; top: 38px; left: 52px; width: 430px'">
        @for (o of offers(); track o.put; let k = $index) {
          <button type="button" class="stepline" [class.now]="k === at()" (pointerdown)="$event.preventDefault(); take(o)"><span class="mono {{ o.look }}" [style]="'width: 170px'">{{ o.put }}</span><span class="mut cut">{{ o.note }}</span></button>
        }
        <div class="menu-line"></div><span class="small">Enter takes it, arrows choose, Esc closes</span>
      </div>
    }
    @if (checked.value(); as c) {
      @if (c.ok) {
        <p class="grn half">gives a {{ sign[c.type ?? 'any'] }}, no errors</p>
      } @else {
        @for (m of wrong(); track $index) {
          <p class="amb">{{ m.why }}
            @if (m.perhaps) {
              Did you mean <button type="button" class="link mono" (click)="repair(m)">{{ m.perhaps }}</button>
            }
          </p>
        }
      }
    }
  `,
})
export class FormulaField {
  readonly d = input.required<Dataset>();
  readonly table = input.required<string>();
  readonly steps = input<readonly Step[]>([]);
  /** It speaks of many rows: a summary. */
  readonly group = input(false, { transform: booleanAttribute });
  readonly value = model.required<string>();
  readonly fine = output<boolean>();
  private readonly shell = inject(Shell);
  private readonly box = viewChild.required<ElementRef<HTMLInputElement>>('box');
  protected readonly sign = SIGN;
  protected readonly offers = signal<readonly Offer[]>([]);
  protected readonly at = signal(0);
  private from = 0;
  readonly columns = resource({
    params: () => ({ table: this.table(), steps: this.steps() }),
    loader: ({ params: p, abortSignal }) => (p.steps.length ? this.d().rowsOf(p.table, p.steps, { start: 0, count: 1, stop: abortSignal }).then((g) => g.columns) : Promise.resolve(this.d().known(p.table))),
  });
  readonly checked = resource({
    params: () => (this.value().replace(/^=/, '').trim() ? { f: this.value(), table: this.table(), steps: this.steps() } : undefined),
    loader: async ({ params: p, abortSignal }) => {
      await new Promise((ok) => setTimeout(ok, 180));
      return abortSignal.aborted ? undefined : this.d().check(p.table, p.f, p.steps, this.group(), abortSignal);
    },
  });
  protected readonly wrong = computed(() => (this.checked.value()?.ok === false ? mistakes(this.d(), this.value(), (this.columns.value() ?? []).map((c) => c.name), this.checked.value()!) : []));
  constructor() {
    effect(() => this.fine.emit(!!this.checked.value()?.ok));
  }
  protected typed(text: string): void {
    this.value.set(text);
    const el = this.box().nativeElement;
    const left = text.slice(0, el.selectionStart ?? text.length);
    const m = /(\[[^\]]*|[\p{L}_][\p{L}\p{N}_.]*)$/u.exec(left);
    // inside quotes nothing is a name
    if (!m || (left.match(/"/g)?.length ?? 0) % 2) return this.offers.set([]);
    this.from = m.index;
    const open = m[0].startsWith('[');
    const w = m[0].replace('[', '').toLowerCase();
    const d = this.d();
    const all: Offer[] = [
      ...(this.columns.value() ?? []).map((c) => ({ put: `[${c.name}]`, look: 'teal', note: `${SIGN[c.type]}, ${this.group() ? 'all its values' : 'the value of this row'}` })),
      ...(open ? [] : [
        ...d.summaries().map((s) => ({ put: s.name, look: '', note: `summary: ${s.text.formula.replace(/^=/, '')}` })),
        ...d.inputs().map((s) => ({ put: s.name, look: '', note: `input, now ${String(d.parameters()[s.name])}` })),
        ...(d.catalog()?.functions ?? []).map((f) => ({ put: `${f.name}(`, look: 'pur', note: f.text })),
      ]),
    ];
    const has = all.filter((o) => o.put.replace('[', '').toLowerCase().startsWith(w));
    this.offers.set([...has, ...(w.length > 1 ? all.filter((o) => !has.includes(o) && o.put.toLowerCase().includes(w)) : [])].slice(0, 8));
    this.at.set(0);
  }
  protected take(o: Offer): void {
    const el = this.box().nativeElement;
    const end = el.selectionStart ?? this.value().length;
    this.put(this.from, end, o.put);
  }
  private put(from: number, to: number, text: string): void {
    const v = this.value();
    this.value.set(v.slice(0, from) + text + v.slice(to));
    this.offers.set([]);
    setTimeout(() => {
      const el = this.box().nativeElement;
      el.focus();
      el.setSelectionRange(from + text.length, from + text.length);
    });
  }
  /** Something chosen beside the field goes to the cursor. */
  insert(text: string): void {
    const el = this.box().nativeElement;
    this.put(el.selectionStart ?? this.value().length, el.selectionEnd ?? this.value().length, text);
  }
  protected repair(m: Mistake): void {
    if (m.at === null) return;
    const from = this.value().indexOf(m.was, m.at);
    if (from >= 0) this.put(from, from + m.was.length, m.perhaps);
  }
  protected async functions(): Promise<void> {
    const f = await this.shell.window<Fn>(Functions, { d: this.d() });
    if (f) this.insert(`${f.name}(`);
  }
  protected key(e: KeyboardEvent): void {
    const n = this.offers().length;
    if (!n) return;
    if (e.key === 'ArrowDown') this.at.update((k) => (k + 1) % n);
    else if (e.key === 'ArrowUp') this.at.update((k) => (k + n - 1) % n);
    else if (e.key === 'Enter' || e.key === 'Tab') this.take(this.offers()[this.at()]!);
    else if (e.key === 'Escape') this.offers.set([]);
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
  protected shut(): void {
    this.offers.set([]);
  }
}
