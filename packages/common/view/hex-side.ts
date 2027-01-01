import { Component, computed, inject, input, signal } from '@angular/core';
import { count } from '../data';
import { Shell } from '../frame/shell';
import { Kv, Seg } from '../ui/parts';
import { HexModel, address, hex, spaced } from './hex-model';
import { Viewed } from './viewed';

/** Beside the bytes: what stands at the cursor, or what one is doing there. */
@Component({
  selector: 'v-hex-side',
  imports: [Kv, Seg],
  template: `
    @switch (m().mode()) {
      @case ('chosen') {
        <section class="part"><v-kv [of]="[['From', ad(m().chosen()[0])], ['To', ad(m().chosen()[1])], ['Length', count(m().length()) + ' bytes']]" /></section>
        <section class="part">
          <h3>Sums, only when asked</h3>
          <dl class="kv"><dt>CRC-32</dt><dd class="mono">{{ sum()?.crc32 ?? '' }}</dd><dt>Adler-32</dt><dd class="mono">{{ sum()?.adler32 ?? '' }}</dd></dl>
          <div class="mut">SHA-256</div>
          <p class="mono lines" [style]="'min-height: 38px; font-size: 12px; overflow-wrap: anywhere'">{{ sum()?.sha256 ?? '' }}</p>
          @if (busy()) {
            <button type="button" class="btn" (click)="busy.set(false)">Stop, {{ part() }} %</button>
          } @else {
            <div class="line"><button type="button" class="btn main" (click)="work(false)">Work them out</button><button type="button" class="btn" (click)="work(true)">Whole file</button></div>
          }
          <p class="small">For the whole file, too, with progress and a way to stop.</p>
        </section>
        <section class="part"><h3>More notations</h3><p class="small">Base32, Base58, Base85, Ascii85, %20, \\x41, HTML, Quoted-Printable</p></section>
      }
      @case ('find') {
        <section class="part">
          <h3>Found: {{ m().found().length }}{{ m().found().length >= 1000 ? ' and more' : '' }}</h3>
          <div [style]="'overflow: auto; max-height: 320px'">
            @for (f of m().found().slice(0, 200); track f) {
              <button type="button" class="left-row mono" [attr.aria-current]="$index === m().foundNow()" (click)="m().foundNow.set($index); m().go(f, m().foundWide())">{{ ad(f) }}</button>
            }
          </div>
        </section>
        <section class="part">
          <h3>How to write it</h3>
          <dl class="kv"><dt class="mono">4D 5A</dt><dd>these two bytes</dd><dt class="mono">4D ??</dt><dd>any byte behind 4D</dd><dt>Text</dt><dd>in the letters you choose</dd><dt>Number</dt><dd>in a kind: u16, f32 ..</dd></dl>
        </section>
        <section class="part"><p class="small">A long file is searched piece by piece and can be stopped.</p></section>
      }
      @case ('change') {
        <section class="part">
          <h3>Changes: {{ m().different().length }}</h3>
          @if (m().made().at(-1); as c) {
            <button type="button" class="box now" [style]="'display: block; width: 100%; text-align: left'" (click)="m().go(c.at)">
              <div class="mono">{{ ad(c.at) }}</div>
              <div class="mono">{{ sp(c.was) || 'nothing' }} <span class="mut">becomes</span>&ngsp;<span class="amb">{{ sp(c.now) || 'nothing' }}</span></div>
            </button>
            <button type="button" class="link" (click)="back()">Take it back</button>
          } @else {
            <p class="small">Click a byte and type two digits.</p>
          }
        </section>
        <section class="part">
          <h3>Write it another way</h3>
          <v-seg name="What is typed" [of]="[['text', 'Letters'], ['hex', 'Bytes']]" [(value)]="kind" />
          <div class="line gap"><input #t class="field" [style]="'flex: 1; min-width: 0'" aria-label="Value" (keydown.enter)="write(t.value)" /><button type="button" class="btn" [style]="'min-width: 0'" (click)="write(t.value)">Apply</button></div>
          <p class="small">It overwrites as many bytes as it has. With "Insert" it moves the rest.</p>
          <button type="button" class="link" (click)="m().mode.set('value')">Write a number or a time ..</button>
        </section>
        <section class="part"><p class="small">The file itself is untouched until you save. Changes are kept as a list, so undo goes back to the beginning.</p></section>
      }
      @case ('value') {
        <section class="part"><v-kv [of]="where()" /></section>
        <section class="part">
          <h3>New value</h3>
          <input #n class="field" [style]="'width: 180px'" aria-label="New value" [value]="value()" (input)="value.set(n.value); look()" (keydown.enter)="over()" />
          <p class="small">as 40, 0x28 or 0b101000; a time as 2026-12-30 14:05:00</p>
        </section>
        <section class="part">
          <h3>The bytes</h3>
          <dl class="kv"><dt>before</dt><dd class="mono">{{ sp(m().number()?.hex ?? '') }}</dd><dt>after</dt><dd class="mono amb">{{ sp(after()) || '-' }}</dd></dl>
          @if (why()) {
            <p class="small amb">{{ why() }}</p>
          }
          <div class="line gap"><button type="button" class="btn main" [disabled]="!after()" (click)="over()">Overwrite {{ after().length / 2 || '' }} bytes</button><button type="button" class="btn" (click)="m().mode.set('change')">Cancel</button></div>
        </section>
        <section class="part">
          <h3>Times can be written, too</h3>
          <div class="line" [style]="'flex-wrap: wrap'">
            @for (k of times; track k[0]) {
              <button type="button" class="btn" [style]="'min-width: 0'" [attr.aria-pressed]="time() === k[0]" (click)="time.set(time() === k[0] ? '' : k[0]); look()">{{ k[1] }}</button>
            }
          </div>
          <p class="small">In UTC. A date that the kind cannot hold is refused.</p>
        </section>
        <section class="part"><p class="small">Then it is one of the changes, with undo. The file stays as it is until you save.</p></section>
      }
      @case ('save') {
        <section class="part"><h3>Not written yet</h3><p class="small">Nothing happens to the file before you press "Save".</p></section>
      }
      @default {
        <section class="part">
          <v-seg name="Which end comes first" [of]="[[false, 'little end'], [true, 'large end']]" [width]="131" [value]="m().big()" (valueChange)="m().big.set($event)" />
        </section>
        @if (m().seen(); as s) {
          <section class="part">
            <h3>Bits of the byte {{ byte() }}</h3>
            <div class="bits">
              @for (b of bits(); track $index) {
                <span><b [class.on]="b === '1'">{{ b }}</b><small>{{ 7 - $index }}</small></span>
              }
            </div>
          </section>
          <section class="part"><h3>Characters</h3><v-kv class="tight" [of]="signs()" /></section>
          <section class="part"><h3>Numbers with a point</h3><v-kv class="tight" [of]="points()" /></section>
          <section class="part"><h3>Times, all in UTC</h3><v-kv class="tight" [of]="when()" /></section>
        }
        <section class="part">
          <h3>The chosen number as an address</h3>
          <div class="line"><span class="mut" [style]="'width: 90px'">Counted from</span><input #b class="field mono" [style]="'width: 150px'" aria-label="Counted from" [value]="base()" (input)="base.set(b.value)" /></div>
          <div class="line"><span class="mut" [style]="'flex: 1'">Leads to</span><span class="mono half">{{ to() === null ? 'nowhere in this file' : ad(to()!) }}</span></div>
          <div class="line"><button type="button" class="btn" [disabled]="to() === null" (click)="m().go(to()!)">Go there</button><button type="button" class="btn" (click)="m().back()">Back</button></div>
        </section>
      }
    }
  `,
})
export class HexSide {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => HexModel.of(this.v()));
  protected readonly ad = address;
  protected readonly sp = spaced;
  protected readonly count = count;
  protected readonly kind = signal<'text' | 'hex'>('text');
  protected readonly value = signal('');
  protected readonly after = signal('');
  protected readonly why = signal('');
  protected readonly time = signal('');
  protected readonly base = signal('0x0');
  protected readonly busy = signal(false);
  protected readonly part = signal(0);
  protected readonly times = [['unix32', 'Unix'], ['unixms', 'Unix, ms'], ['filetime', 'FILETIME'], ['dos', 'DOS'], ['ole', 'Office']] as const;

  private readonly type = computed(() => {
    const t = this.m().type();
    const order = this.m().big() ? 'be' : 'le';
    if (this.time()) return this.time() + order;
    return /^(u8|i8|u?leb128)$/.test(t) ? t : t + order;
  });
  protected readonly byte = computed(() => hex(parseInt(this.bits().join('') || '0', 2)));
  protected readonly bits = computed(() => [...(this.m().seen()?.bits ?? '').replace(/^0b|\D/g, '')].slice(0, 8));
  protected readonly signs = computed(() =>
    (this.m().seen()?.characters ?? []).filter((c) => /^(ascii|utf-8|utf-16(le|be)?)$/i.test(c.as)).map((c) => [c.as.toUpperCase(), c.text === null ? 'no character' : `${c.text}${c.code ? `  ${c.code}` : ''}`] as const),
  );
  protected readonly points = computed(() => {
    const by = new Map(this.m().seen()?.numbers.map((n) => [n.type, n]) ?? []);
    const big = this.m().big();
    return ([['f16', '16 bits'], ['bf16', '16 bits, bfloat'], ['f32', '32 bits'], ['f64', '64 bits']] as const).map(([t, name]) => {
      const n = by.get(t);
      const note = big ? n?.be_note : n?.le_note;
      return [name, ((big ? n?.be : n?.le) ?? 'too few bytes') + (note ? `, ${note}` : '')] as const;
    });
  });
  protected readonly when = computed(() => {
    const names: Readonly<Record<string, string>> = { unix32: 'Unix, seconds', unix64: 'Unix, 64 bits, s', unixms: 'Unix, 64 bits, ms', filetime: 'Windows, FILETIME', ole: 'Office, days', dos: 'DOS, no zone' };
    return (this.m().seen()?.times ?? []).filter((t) => t.type in names).map((t) => [names[t.type]!, ((this.m().big() ? t.be : t.le) ?? 'out of range').replace(/^ERR: /, '').replace(/^([\d-]+ \d\d:\d\d:\d\d).*$/, '$1')] as const);
  });
  /** Where the chosen number leads, counted from the place in the field. */
  protected readonly to = computed(() => {
    const n = this.m().number();
    const from = Number(this.base().trim() || 'x');
    const v = Number(n?.value ?? 'x');
    const at = from + v;
    return Number.isSafeInteger(at) && at >= 0 && at < (this.v().hex.state()?.size ?? 0) ? at : null;
  });
  protected readonly where = computed(() => {
    const m = this.m();
    const n = m.number();
    if (!n) return [];
    return [['Kind', n.type], ['Order', n.own || n.n === 1 ? 'has none' : m.big() ? 'large end first' : 'little end first'], ['Place', `0x${hex(m.at0())} to 0x${hex(m.at0() + n.n - 1)}`], ['Now', n.value ?? 'too few bytes']] as const;
  });
  protected readonly sum = computed(() => {
    const s = this.m().sums();
    const [a, b] = this.m().chosen();
    const size = this.v().hex.state()?.size ?? 0;
    return s?.ready && ((s.at === a && s.n === b - a + 1) || (s.at === 0 && s.n === size)) ? s : null;
  });

  protected async work(all: boolean): Promise<void> {
    const v = this.v();
    const m = this.m();
    const [a, b] = all ? [0, (v.hex.state()?.size ?? 1) - 1] : m.chosen();
    this.busy.set(true);
    this.part.set(0);
    let first = true;
    await this.shell.try(async () => {
      while (this.busy()) {
        const s = await v.hex.ask<NonNullable<ReturnType<HexModel['sums']>>>({ do: 'sum', at: a, length: b - a + 1, again: first });
        first = false;
        this.part.set(Math.floor((100 * s.done) / Math.max(1, s.n)));
        if (s.ready) return m.sums.set(s);
      }
    });
    this.busy.set(false);
    if (all && m.sums()?.ready) m.go(0, (v.hex.state()?.size ?? 1), false);
  }
  protected back(): void {
    void this.shell.try(() => this.m().undo(this.v()));
  }
  protected write(text: string): void {
    if (!text) return;
    const m = this.m();
    const v = this.v();
    void this.shell.try(async () => {
      if (!(await v.write(v.hex, 'hex'))) return;
      const made = await v.hex.ask<{ n: number; hex: string }>(this.kind() === 'text' ? { do: 'make', text, as: m.letters() } : { do: 'make', hex: text });
      const size = v.hex.state()?.size ?? 0;
      await m.change(v, m.at0(), made.hex.replace(/\s/g, ''), m.insert() ? 0 : Math.min(made.n, size - m.at0()), m.insert());
    });
  }
  private asked = 0;
  protected look(): void {
    const no = ++this.asked;
    this.why.set('');
    if (!this.value().trim()) return this.after.set('');
    this.v().hex.ask<{ hex: string }>({ do: 'make', value: this.value().trim(), type: this.type() }).then(
      (r) => no === this.asked && this.after.set(r.hex.replace(/\s/g, '')),
      (e: unknown) => no === this.asked && (this.after.set(''), this.why.set(e instanceof Error ? e.message : String(e))),
    );
  }
  protected over(): void {
    const h = this.after();
    const m = this.m();
    if (!h) return;
    void this.shell.try(async () => {
      if (!(await this.v().write(this.v().hex, 'hex'))) return;
      await m.change(this.v(), m.at0(), h, h.length / 2, false);
      this.value.set('');
      this.after.set('');
      m.mode.set('change');
    });
  }
}
