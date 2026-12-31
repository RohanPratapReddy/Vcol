import { Component, computed, effect, input, signal, untracked } from '@angular/core';
import { count } from '../data';
import { Icon } from '../ui/icon';
import { Kv, Meter } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { Bytes } from './bytes';
import { HexModel, address } from './hex-model';
import { Viewed } from './viewed';

export interface Even {
  readonly at: number;
  readonly n: number;
  readonly done: number;
  readonly ready: boolean;
  readonly entropy: number;
  readonly is: string | null;
  readonly warning: string | null;
  readonly note: string | null;
  readonly part?: { readonly at: number; readonly n: number } | null;
  readonly each: number;
  readonly parts: readonly number[];
  readonly values: number;
  readonly often: { readonly byte: number | string; readonly count: number };
}
export class EvenModel {
  readonly now = signal<Even | null>(null);
  readonly runs = signal(false);
  readonly problem = signal('');
  private static readonly all = new WeakMap<Viewed, EvenModel>();
  static of(v: Viewed): EvenModel {
    let m = EvenModel.all.get(v);
    if (!m) EvenModel.all.set(v, (m = new EvenModel()));
    return m;
  }
  /** Reads the file step by step; whoever does not ask any more has stopped it. */
  async read(v: Viewed): Promise<void> {
    if (this.runs()) return;
    this.runs.set(true);
    this.problem.set('');
    v.ends.push(() => this.runs.set(false));
    try {
      await v.session('hex');
      let again = true;
      while (this.runs()) {
        const r = await v.hex.ask<Even>({ do: 'entropy', at: 0, length: v.hex.state()!.size, again });
        again = false;
        this.now.set(r);
        if (r.ready) break;
      }
    } catch (e) {
      this.problem.set(messageOf(e));
    } finally {
      this.runs.set(false);
    }
  }
}
const H = 172;

/** How evenly the bytes are used, and whether that looks as if the file were encrypted. */
@Component({
  selector: 'v-entropy',
  imports: [Icon, Meter, Bytes],
  host: { class: 'sheet' },
  template: `
    <div class="view-main" [style]="'overflow-y: auto'">
      @if (m().problem()) {
        <p class="wait">{{ m().problem() }}</p>
      }
      @if (m().now(); as e) {
        @if (!e.ready) {
          <div class="box line" [style]="'min-height: 64px'">
            <div [style]="'flex: 1'"><div class="half">{{ m().runs() ? 'Reading' : 'Stopped' }}: {{ count(e.done) }} of {{ count(e.n) }} bytes</div><v-meter class="gap" name="Read" [part]="e.done" [all]="e.n" /></div>
            <button type="button" class="btn" (click)="m().runs() ? m().runs.set(false) : m().read(v())">{{ m().runs() ? 'Stop' : 'Go on' }}</button>
          </div>
        } @else if (e.warning) {
          <div class="note" role="alert"><v-icon name="warn" class="amb" /><b [style]="'font-weight: 500'">Warning: This file might be <strong>Encrypted!</strong></b><span>{{ e.note }}</span></div>
        } @else {
          <div class="box line" [style]="'min-height: 64px'"><v-icon name="tick" class="grn" /><div><div class="half">No warning{{ e.is ? ': its first bytes say that it is ' + e.is : '' }}</div><div class="mut">{{ e.note ?? 'The bytes are used as unevenly as in readable files.' }}</div></div></div>
        }
        <div class="line" [style]="'align-items: flex-start; gap: 40px; margin-top: 20px'">
          <div [style]="'width: 316px'"><h3>{{ e.ready ? 'Entropy of the whole file' : 'Entropy so far' }}</h3><span class="bignum">{{ e.entropy.toFixed(4) }}</span>&ngsp;<span class="mut">of 8 bits per byte</span></div>
          <div [style]="'flex: 1; padding-top: 34px'">
            <v-meter name="Entropy" [big]="true" [part]="e.entropy" [all]="8" />
            <div class="small" [style]="'display: flex; justify-content: space-between'"><span>0: always the same byte</span><span>8: like random bytes</span></div>
          </div>
        </div>
        <div class="line" [style]="'margin-top: 18px'"><h3 [style]="'margin: 0'">Stretch by stretch</h3><span class="small">{{ e.parts.length }} stretches of {{ count(e.each) }} bytes each. Click one: its bytes open in Hex</span></div>
        <div [style]="'display: grid; grid-template-columns: 30px 1fr; margin-top: 12px'">
          <div [style]="'position: relative'">
            @for (g of [0, 2, 4, 6, 8]; track g) {
              <span class="small" [style]="'position: absolute; right: 8px'" [style.top.px]="y(g) - 9">{{ g }}</span>
            }
          </div>
          <div [style]="'position: relative'" (pointermove)="over($event, e)" (pointerleave)="near.set(null)" (click)="open(e)">
            <svg [attr.viewBox]="'0 0 ' + all(e) + ' ' + h" preserveAspectRatio="none" [style]="'display: block; width: 100%; cursor: pointer'" [style.height.px]="h" role="img" [attr.aria-label]="'Entropy of ' + e.parts.length + ' stretches'">
              @for (g of [0, 2, 4, 6, 8]; track g) {
                <line x1="0" [attr.x2]="all(e)" [attr.y1]="y(g)" [attr.y2]="y(g)" stroke="var(--line)" vector-effect="non-scaling-stroke" />
              }
              @if (!e.ready) {
                <rect [attr.x]="e.parts.length" y="0" [attr.width]="all(e) - e.parts.length" [attr.height]="h" fill="var(--bar)" />
              }
              @if (near(); as n) {
                <rect [attr.x]="n.k" y="0" width="1" [attr.height]="h" fill="var(--cho)" />
              }
              <path [attr.d]="line(e)" fill="none" stroke="var(--blu)" stroke-width="2" vector-effect="non-scaling-stroke" />
            </svg>
            @if (near(); as n) {
              <div class="box" [style]="'position: absolute; top: 8px; padding: 4px 10px; pointer-events: none; white-space: nowrap'" [style.left.%]="n.k < all(e) / 2 ? (100 * (n.k + 2)) / all(e) : null" [style.right.%]="n.k < all(e) / 2 ? null : 100 - (100 * (n.k - 1)) / all(e)"><b>{{ n.value.toFixed(2) }}</b>&ngsp;<span class="mono small">{{ ad(n.k * e.each) }}</span></div>
            }
            <div class="mono mut" [style]="'display: flex; justify-content: space-between; font-size: 11.5px'"><span>0x00000000</span><span>{{ ad(e.n - 1) }}</span></div>
          </div>
        </div>
        <h3 [style]="'margin: 18px 0 8px'">First bytes</h3>
        <v-bytes name="First bytes" [of]="v().hex" [rows]="3" [at]="-1" />
      } @else if (!m().problem()) {
        <p class="wait">Reading ..</p>
      }
    </div>
    <div class="foot">
      <span class="said">{{ m().now()?.ready ? 'Worked out from all ' + count(m().now()!.n) + ' bytes. Nothing was changed' : 'You can go on working, nothing waits for this' }}</span>
      @if (m().now()?.ready) {
        <button type="button" class="btn" (click)="m().read(v())">Read it again</button>
        <button type="button" class="btn main" (click)="v().way.set('hex')">Show in Hex</button>
      }
    </div>
  `,
})
export class Entropy {
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => EvenModel.of(this.v()));
  protected readonly near = signal<{ readonly k: number; readonly value: number } | null>(null);
  protected readonly h = H;
  protected readonly count = count;
  protected readonly ad = address;
  protected readonly y = (v: number): number => H - 1 - (v / 8) * (H - 2);
  protected readonly all = (e: Even): number => Math.max(e.parts.length, Math.ceil(e.n / Math.max(1, e.each)), 1);
  protected readonly line = (e: Even): string => e.parts.map((v, k) => `${k ? 'L' : 'M'}${k},${this.y(v)}L${k + 1},${this.y(v)}`).join('');

  constructor() {
    effect(() => {
      const m = this.m();
      untracked(() => !m.now() && void m.read(this.v()));
    });
    effect(() => {
      const e = this.m().now();
      if (e) this.v().tell(!e.ready ? `Reading, ${Math.floor((100 * e.done) / Math.max(1, e.n))} %` : e.warning ? 'This file might be encrypted' : `Entropy ${e.entropy.toFixed(4)} of 8`, 'entropy');
    });
  }
  protected over(ev: PointerEvent, e: Even): void {
    const box = (ev.currentTarget as HTMLElement).getBoundingClientRect();
    const k = Math.floor(((ev.clientX - box.left) / box.width) * this.all(e));
    const value = e.parts[k];
    this.near.set(value === undefined ? null : { k, value });
  }
  protected open(e: Even): void {
    const n = this.near();
    if (!n) return;
    const m = HexModel.of(this.v());
    m.mode.set('look');
    m.go(Math.min(e.n - 1, n.k * e.each));
    this.v().way.set('hex');
  }
}

@Component({
  selector: 'v-entropy-side',
  imports: [Kv],
  template: `
    @if (m().now(); as e) {
      <section class="part"><v-kv [of]="[['Read', e.ready ? 'the whole file' : part(e) + ' %'], ['Its first bytes say', e.is ?? 'nothing'], ['Different bytes', e.values + ' of 256'], ['Most often', e.often.byte + ', ' + count(e.often.count) + ' times']]" /></section>
      @if (!e.ready) {
        <section class="part"><h3>No verdict yet</h3><p class="small">A warning comes only after the whole file was read. A readable beginning can stand before an encrypted rest.</p></section>
      } @else if (e.warning) {
        <section class="part"><h3>Might be, not is</h3><p class="small">{{ e.is ? 'The file itself says it was encrypted. Whether that is true, only the right password shows.' : 'Encrypted and very well packed bytes look the same. From them alone nobody can tell.' }}</p></section>
        <section class="part"><h3>If you did not expect this</h3><p class="small">Look at an older state or another copy before you do anything with it.</p></section>
        <section class="part"><h3>Before you change a byte</h3><p class="small">One changed byte can be enough, and the file may never be decrypted again.</p></section>
        <section class="part"><h3>What Vcol does</h3><p class="small">Vcol does not try to open it and does not ask for its password.</p></section>
      } @else {
        <section class="part"><h3>Why there is no warning</h3><p class="small">{{ e.is ? 'Random looking bytes are normal in a packed file. Its first bytes name a known kind.' : 'The bytes are not used evenly enough to look random.' }}</p></section>
        <section class="part"><h3>What this does not prove</h3><p class="small">The first bytes can be wrong. Unpack the file to be sure that it is what it says.</p></section>
      }
      <section class="part"><h3>Short stretches</h3><p class="small">They stay a little below 8, even when their bytes are random.</p></section>
    }
  `,
})
export class EntropySide {
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => EvenModel.of(this.v()));
  protected readonly count = count;
  protected readonly part = (e: Even): number => Math.floor((100 * e.done) / Math.max(1, e.n));
}
