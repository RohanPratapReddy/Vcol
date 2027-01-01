import { Component, ElementRef, computed, effect, inject, input, output, signal } from '@angular/core';

export interface LinePair {
  readonly a: string | null;
  readonly b: string | null;
  readonly same: boolean;
  readonly noA: number;
  readonly noB: number;
}
/** Lines that belong together. Equal ends are cut off first; the middle by the shortest way of changes (Myers), and in one block when it is too long for that. */
export function pairs(x: string, y: string): readonly LinePair[] {
  const a = x.split('\n');
  const b = y.split('\n');
  let from = 0;
  let ea = a.length;
  let eb = b.length;
  while (from < ea && from < eb && a[from] === b[from]) from++;
  while (ea > from && eb > from && a[ea - 1] === b[eb - 1]) (ea--, eb--);
  const keep = common(a.slice(from, ea), b.slice(from, eb));
  const out: LinePair[] = [];
  let i = 0;
  let j = 0;
  const both = (to: number, tj: number): void => {
    // what changed between two equal lines stands side by side
    while (i < to || j < tj) {
      const l = i < to ? a[i]! : null;
      const r = j < tj ? b[j]! : null;
      out.push({ a: l, b: r, same: false, noA: l === null ? 0 : i + 1, noB: r === null ? 0 : j + 1 });
      if (l !== null) i++;
      if (r !== null) j++;
    }
  };
  const equal = (n: number): void => {
    for (let k = 0; k < n; k++, i++, j++) out.push({ a: a[i]!, b: b[j]!, same: true, noA: i + 1, noB: j + 1 });
  };
  equal(from);
  for (const [p, q] of keep) {
    both(from + p, from + q);
    equal(1);
  }
  both(ea, eb);
  equal(a.length - ea);
  return out;
}
function common(a: readonly string[], b: readonly string[]): readonly (readonly [number, number])[] {
  const n = a.length;
  const m = b.length;
  const most = Math.min(n + m, 2000);
  if (!n || !m) return [];
  let v = new Int32Array(2 * most + 3);
  const steps: Int32Array[] = [];
  const o = most + 1;
  for (let d = 0; d <= most; d++) {
    steps.push(v.slice());
    for (let k = -d; k <= d; k += 2) {
      let x = k === -d || (k !== d && v[o + k - 1]! < v[o + k + 1]!) ? v[o + k + 1]! : v[o + k - 1]! + 1;
      while (x < n && x - k < m && a[x] === b[x - k]) x++;
      v[o + k] = x;
      if (x >= n && x - k >= m) return back(steps, d, n, m, o);
    }
  }
  return [];
}
function back(steps: readonly Int32Array[], last: number, n: number, m: number, o: number): readonly (readonly [number, number])[] {
  const out: (readonly [number, number])[] = [];
  let x = n;
  let y = m;
  for (let d = last; d >= 0; d--) {
    const v = steps[d]!;
    const k = x - y;
    const down = k === -d || (k !== d && v[o + k - 1]! < v[o + k + 1]!);
    const px = d ? (down ? v[o + k + 1]! : v[o + k - 1]!) : 0;
    const py = d ? px - (down ? k + 1 : k - 1) : 0;
    const sx = d ? (down ? px : px + 1) : 0;
    while (x > sx) out.push([--x, --y]);
    x = px;
    y = py;
  }
  return out.reverse();
}

/** Two texts side by side. What is different is marked by a bar and a sign, not by colour alone. */
@Component({
  selector: 'v-two-texts',
  host: { class: 'sheet' },
  template: `
    <div class="box" [style]="'flex: 1; min-height: 0; overflow: auto'">
      <div [style]="'position: sticky; top: 0; display: grid; grid-template-columns: 1fr 1fr; border-bottom: 1px solid var(--line); background: var(--bar)'"><b [style]="'padding: 8px 14px'">{{ nameA() }}</b><b [style]="'padding: 8px 14px; border-left: 1px solid var(--line)'">{{ nameB() }}</b></div>
      @for (p of shown(); track $index) {
        <div [style]="'display: grid; grid-template-columns: 1fr 1fr'" [attr.data-at]="starts().get(p) ?? null">
          <div [style]="'display: grid; grid-template-columns: 52px 18px minmax(0, 1fr); padding: 3px 10px 3px 0; border-left: 4px solid transparent; line-height: 22px'" [style.background]="p.same ? null : 'var(--bar)'" [style.border-left-color]="p.same || p.a === null ? 'transparent' : 'var(--mut)'"><span class="mono mut" [style]="'text-align: right'">{{ p.noA || '' }}</span><span class="mono" [style]="'text-align: center'">{{ p.same || p.a === null ? '' : p.b === null ? '−' : '≠' }}</span><span [style]="'white-space: pre-wrap; overflow-wrap: anywhere'">{{ p.a }}</span></div>
          <div [style]="'display: grid; grid-template-columns: 52px 18px minmax(0, 1fr); padding: 3px 10px 3px 0; border-left: 4px solid var(--line); line-height: 22px'" [style.background]="p.same ? null : 'var(--bar)'" [style.border-left-color]="p.same || p.b === null ? 'transparent' : 'var(--blu)'"><span class="mono mut" [style]="'text-align: right'">{{ p.noB || '' }}</span><span class="mono" [style]="'text-align: center'">{{ p.same || p.b === null ? '' : p.a === null ? '+' : '≠' }}</span><span [style]="'white-space: pre-wrap; overflow-wrap: anywhere'">{{ p.b }}</span></div>
        </div>
      }
      @if (all().length > most()) {
        <button type="button" class="btn" [style]="'margin: 10px 14px'" (click)="most.set(most() * 4)">Show more lines</button>
      }
    </div>
  `,
})
export class TwoTexts {
  readonly a = input.required<string>();
  readonly b = input.required<string>();
  readonly nameA = input('Then');
  readonly nameB = input('Now');
  readonly places = output<number>();
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  protected readonly all = computed(() => pairs(this.a(), this.b()));
  protected readonly most = signal(3000);
  protected readonly shown = computed(() => this.all().slice(0, this.most()));
  protected readonly starts = computed(() => {
    const m = new Map<LinePair, number>();
    this.all().forEach((p, k) => !p.same && (k === 0 || this.all()[k - 1]!.same) && m.set(p, m.size));
    return m;
  });
  readonly count = computed(() => this.starts().size);
  readonly at = signal(0);
  constructor() {
    effect(() => this.places.emit(this.count()));
  }
  /** The lines of the place that is looked at. */
  readonly here = computed<readonly LinePair[]>(() => {
    const all = this.all();
    const from = all.indexOf([...this.starts()].find((x) => x[1] === this.at())?.[0] ?? all[0]!);
    let to = from;
    while (to < all.length && !all[to]!.same) to++;
    return all.slice(Math.max(0, from), to);
  });
  /** The newer text with this place as it was in the older one. */
  asBefore(): string {
    const here = new Set(this.here());
    return this.all().map((p) => (here.has(p) ? p.a : p.b)).filter((l) => l !== null).join('\n');
  }
  go(way: number): void {
    this.at.update((n) => n + way);
    const row = [...this.starts()].find((s) => s[1] === this.at())?.[0];
    if (row && this.all().indexOf(row) >= this.most()) this.most.set(this.all().indexOf(row) + 500);
    setTimeout(() => this.host.querySelector(`[data-at="${this.at()}"]`)?.scrollIntoView({ block: 'center' }));
  }
}
