import { Component, ElementRef, computed, effect, inject, input, resource, signal, untracked, viewChild } from '@angular/core';
import { copyText, count, plural } from '../data';
import { Shell } from '../frame/shell';
import { Icon } from '../ui/icon';
import type { IconName } from '../ui/icons';
import { Pick, Seg } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { Bytes, Mark } from './bytes';
import { HexModel, Inspected, LETTERS, Num, address, hex, place, spaced } from './hex-model';
import { Viewed } from './viewed';

const WHOLE: readonly (readonly [string, string | null, string | null])[] = [['8 bits', 'i8', 'u8'], ['16 bits', 'i16', 'u16'], ['24 bits', 'i24', 'u24'], ['32 bits', 'i32', 'u32'], ['64 bits', 'i64', 'u64'], ['LEB128', 'leb128', 'uleb128']];
const NOTATIONS: readonly (readonly [string, string])[] = [['hex-spaced', 'Hex'], ['c', 'C array'], ['escaped', '\\x41'], ['base64', 'Base64'], ['base32', 'Base32'], ['base58', 'Base58'], ['base85', 'Base85'], ['ascii85', 'Ascii85'], ['percent', '%20'], ['html', 'HTML'], ['quoted-printable', 'Quoted-Printable']];

@Component({
  selector: 'v-hex',
  imports: [Bytes, Seg, Pick, Icon],
  host: { class: 'sheet', '(keydown)': 'key($event)' },
  template: `
    @if (problem()) {
      <p class="wait">{{ problem() }}</p>
    } @else if (m().mode() === 'save') {
      <div class="body">
        <div class="head"><h1>Before {{ v().name }} is saved</h1><span class="mut">{{ m().said() }} {{ m().different().length === 1 ? 'is' : 'are' }} different</span></div>
        <table class="plain">
          <thead><tr><th>Address</th><th>Bytes before</th><th>Bytes after</th><th>Letters before</th><th>Letters after</th></tr></thead>
          <tbody>
            @for (d of m().different().slice(0, 200); track $index) {
              <tr><td class="mono">{{ ad(d.at) }}</td><td class="mono">{{ sp(d.was) || 'nothing' }}</td><td class="mono amb">{{ sp(d.now) || 'gone' }}</td><td class="mono">{{ signs(d.was) }}</td><td class="mono">{{ signs(d.now) }}</td></tr>
            }
          </tbody>
        </table>
        @if (m().different().length > 200) {
          <p class="small">and {{ m().different().length - 200 }} more</p>
        }
        <h2>Looked at</h2>
        @for (l of looked.value() ?? []; track l.text) {
          <div class="line" [style]="'min-height: 36px'"><v-icon [name]="l.icon" [class]="l.look" /><span class="half" [style]="'width: 346px'">{{ l.text }}</span><span class="mut">{{ l.note }}</span></div>
        }
        <h2>How it is saved</h2>
        <ol [style]="'margin: 0; padding-left: 18px; line-height: 28px'">
          <li>The new file is written beside the old one.</li>
          <li>It is read again and compared.</li>
          <li>It takes the place of the old one, with the same rights.</li>
        </ol>
        <p class="small">A power cut leaves the old one or the new one, never half of one.</p>
        <div class="note plain"><b>{{ v().keeper.keeps[0] }}</b><span>{{ v().keeper.keeps[1] }}</span></div>
      </div>
      <div class="foot">
        <span class="said"></span>
        <button type="button" class="btn" (click)="m().mode.set('change')">Go on changing</button>
        <button type="button" class="btn main" (click)="save()">Save</button>
      </div>
    } @else {
      <div class="view-bar">
        @switch (m().mode()) {
          @case ('find') {
            <v-seg name="What to look for" [of]="wants" [width]="72" [(value)]="want" />
            <input #q class="field mono" [style]="'flex: 0 1 260px'" [attr.aria-label]="'What to find'" [placeholder]="want() === 'bytes' ? 'FF DB ?? ??' : ''" [value]="text()" (input)="text.set(q.value)" (keydown.enter)="find()" />
            @if (want() === 'number') {
              <v-pick name="Kind of number" [of]="kinds" [(value)]="kind" />
            }
            <button type="button" class="btn main" [disabled]="!text().trim()" (click)="find()">Find</button>
            @if (looking()) {
              <button type="button" class="btn" (click)="stop()">Stop</button>
            }
            <span class="mut">{{ want() === 'bytes' ? '?? is any byte' : want() === 'text' ? 'in ' + letterName() : m().big() ? 'large end first' : 'little end first' }}</span>
          }
          @case ('change') {
            <v-seg name="How to write" [of]="ways" [width]="92" [value]="m().insert()" (valueChange)="m().insert.set($event)" />
            <button type="button" class="btn" [disabled]="!m().made().length" (click)="undo(true)">Undo</button>
            <button type="button" class="btn" [disabled]="!m().undone().length" (click)="undo(false)">Redo</button>
            <span class="mut">Insert moves everything behind it, so it has to be chosen</span>
          }
          @case ('value') {
            <button type="button" class="btn" [disabled]="!m().made().length" (click)="undo(true)">Undo</button>
            <button type="button" class="btn" [disabled]="!m().undone().length" (click)="undo(false)">Redo</button>
            <span class="mut">A value always overwrites, it never moves the rest</span>
          }
          @default {
            <span>Go to</span>
            <input #a class="field mono" [style]="'width: 90px'" aria-label="Address" [value]="'0x' + hx(m().chosen()[0])" (keydown.enter)="goTo(a.value)" />
            <span>In a row</span>
            <v-seg name="Bytes in a row" [of]="pers" [width]="40" [value]="m().per()" (valueChange)="m().per.set($event)" />
            <span>Letters</span>
            <v-pick name="Letters" [of]="letters" [value]="m().letters()" (valueChange)="m().letters.set($event)" />
            <span>Step</span>
            <button type="button" class="btn" [style]="'min-width: 0'" (click)="step(-1)">{{ wide() }} back</button>
            <button type="button" class="btn" [style]="'min-width: 0'" (click)="step(1)">{{ wide() }} on</button>
            <span [style]="'flex: 1'"></span>
            <button type="button" class="btn" (click)="v().entropy.set(true); v().way.set('entropy')">Entropy</button>
          }
        }
      </div>
      <div class="view-main" [style]="'overflow-y: auto'">
        <v-bytes
          [name]="'Bytes of ' + v().name" [of]="v().hex" [per]="m().per()" [letters]="m().letters()" [at]="m().at()" [chosen]="m().chosen()" [marks]="marks()"
          [rows]="m().mode() === 'look' || m().mode() === 'value' ? 11 : m().mode() === 'chosen' ? 10 : 0" [writes]="m().mode() === 'change'" [insert]="m().mode() === 'change' && m().insert()" [turn]="m().turn()"
          (moved)="moved($event)" (typed)="typed($event)" />
        @if (m().mode() === 'chosen') {
          <h2>The {{ count(m().length()) }} chosen {{ m().length() === 1 ? 'byte' : 'bytes' }}, read as text</h2>
          <table class="plain">
            <thead><tr><th [style]="'width: 176px'">Letters</th><th>It reads</th><th [style]="'text-align: right'"></th></tr></thead>
            <tbody>
              @for (t of texts.value() ?? []; track t.as) {
                <tr><td>{{ t.as }}</td><td class="mono cut">{{ t.text }}</td><td class="mut" [style]="'text-align: right'">{{ t.wrong ? pl(t.wrong, 'place') + ' do not fit' : 'fits' }}</td></tr>
              }
            </tbody>
          </table>
          <h2>In another notation</h2>
          <div class="line">
            <div [style]="'flex: 1; min-width: 0'">
              <div class="line"><span class="mut" [style]="'width: 96px'">Base64</span><span class="mono cut">{{ base64.value()?.text }}</span></div>
              <div class="line"><span class="mut" [style]="'width: 96px'">C array</span><span class="mono cut">{{ carray.value()?.text }}</span></div>
            </div>
            <button type="button" class="btn" (click)="copyAs($event)">Copy as ..</button>
          </div>
        } @else if (m().mode() === 'look' || m().mode() === 'value') {
          <div class="line gap" [style]="'min-height: 40px'">
            <span class="strong">Whole numbers from 0x{{ hx(m().at0()) }}</span>
            <span class="small" [style]="'flex: 1'">Click a number: its bytes are marked above</span>
            <v-seg name="How numbers are written" [of]="[[false, 'decimal'], [true, 'hex']]" [width]="71" [(value)]="asHex" />
          </div>
          <table class="numbers">
            <thead>
              <tr><th></th><th colspan="2" class="cutline">little end first</th><th colspan="2">large end first</th></tr>
              <tr class="mut"><th class="small"></th><th class="small">signed</th><th class="small cutline">unsigned</th><th class="small">signed</th><th class="small">unsigned</th></tr>
            </thead>
            <tbody>
              @for (r of table(); track r.name) {
                <tr>
                  <td>{{ r.name }}</td>
                  @for (c of r.cells; track $index) {
                    <td [class.cutline]="$index === 1">
                      @if (c) {
                        <button type="button" [class.on]="c.type === m().type() && (c.own || c.big === m().big())" [disabled]="c.text === null" (click)="take(c.type, c.big, c.own)">{{ c.text ?? 'too few bytes' }}</button>
                      }
                    </td>
                  }
                  @if (r.note) {
                    <td colspan="2" class="mut" [style]="'text-align: left; padding-left: 16px'">{{ r.note }}</td>
                  }
                </tr>
              }
            </tbody>
          </table>
        }
      </div>
      <div class="foot">
        <span class="said">{{ foot() }}</span>
        @switch (m().mode()) {
          @case ('chosen') {
            <button type="button" class="btn" (click)="findSame()">Find the same bytes</button>
            <button type="button" class="btn" [disabled]="!!never()" [title]="never() ?? ''" (click)="write()">Change ..</button>
          }
          @case ('find') {
            <button type="button" class="btn" [disabled]="!m().found().length" (click)="hit(-1)">Before</button>
            <button type="button" class="btn" [disabled]="!m().found().length" (click)="hit(1)">Next</button>
          }
          @case ('change') {
            <button type="button" class="btn" [disabled]="!m().made().length" (click)="away()">Throw my changes away</button>
            <button type="button" class="btn main" [disabled]="!m().made().length" (click)="m().mode.set('save')">Look and save ..</button>
          }
          @case ('value') {
            <button type="button" class="btn" (click)="step(-1)">Before</button>
            <button type="button" class="btn" (click)="step(1)">Next</button>
          }
          @default {
            <button type="button" class="btn" (click)="m().mode.set('find')">Find ..</button>
            <button type="button" class="btn main" [disabled]="!!never()" [title]="never() ?? ''" (click)="write()">Change ..</button>
          }
        }
      </div>
    }
  `,
})
export class Hex {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => HexModel.of(this.v()));
  protected readonly problem = signal('');
  protected readonly asHex = signal(false);
  protected readonly want = signal<'bytes' | 'text' | 'number'>('bytes');
  protected readonly text = signal('');
  protected readonly kind = signal('u32');
  protected readonly looking = signal<AbortController | null>(null);
  private readonly searched = signal('');
  protected readonly wants = [['bytes', 'Bytes'], ['text', 'Text'], ['number', 'Number']] as const;
  protected readonly ways = [[false, 'Overwrite'], [true, 'Insert']] as const;
  protected readonly pers = [[8, '8'], [16, '16'], [32, '32']] as const;
  protected readonly kinds = ['u8', 'i8', 'u16', 'i16', 'u24', 'i24', 'u32', 'i32', 'u64', 'i64', 'f16', 'f32', 'f64', 'leb128', 'uleb128'].map((k) => [k, k] as const);
  protected readonly letters = LETTERS;
  protected readonly letterName = computed(() => LETTERS.find((l) => l[0] === this.m().letters())?.[1] ?? '');
  protected readonly hx = hex;
  protected readonly ad = address;
  protected readonly sp = spaced;
  protected readonly count = count;
  protected readonly pl = plural;
  protected readonly never = computed(() => this.v().keeper.why() ?? (this.v().hex.state()?.own ? 'A file of Vcol is not changed as bytes' : null));
  /** So far one goes on: the length of the chosen number. */
  protected readonly wide = computed(() => this.m().number()?.n ?? 1);

  protected readonly marks = computed<readonly Mark[]>(() => {
    const m = this.m();
    if (m.mode() === 'find') return m.found().map((at, k) => ({ from: at, to: at + m.foundWide() - 1, look: k === m.foundNow() ? 'new' : 'lead' }));
    const n = m.number();
    if (!n || (m.mode() !== 'look' && m.mode() !== 'value')) return [];
    const out: Mark[] = [{ from: m.at0(), to: m.at0() + n.n - 1, look: m.mode() === 'value' ? 'new' : 'in' }];
    const to = n.to?.[0];
    if (m.mode() === 'look' && typeof to === 'number') out.push({ from: to, to: to + 15, look: 'lead' });
    return out;
  });
  protected readonly table = computed(() => {
    const by = new Map(this.m().seen()?.numbers.map((n) => [n.type, n]) ?? []);
    const say = (n: Num | undefined, big: boolean): string | null => {
      if (!n) return null;
      if (n.value !== undefined) return this.asHex() ? (n.hex ? spaced(n.hex) : null) : n.value;
      return this.asHex() ? ((big ? n.be_hex : n.le_hex) ?? null) : big ? n.be : n.le;
    };
    return WHOLE.map(([name, i, u]) => {
      const cell = (t: string | null, big: boolean) => ({ type: t!, big, own: name === 'LEB128' || name === '8 bits', text: this.grouped(say(by.get(t!), big)) });
      const one = name === 'LEB128' || name === '8 bits';
      return { name, cells: one ? [cell(i, false), cell(u, false)] : [cell(i, false), cell(u, false), cell(i, true), cell(u, true)], note: name === 'LEB128' ? '1 byte or longer: it says itself where it ends' : one ? 'one byte has no order' : '' };
    });
  });
  private grouped(s: string | null): string | null {
    return s !== null && /^-?\d{4,}$/.test(s) ? s.replace(/\B(?=(\d{3})+$)/g, ',') : s;
  }

  private readonly bit = computed(() => ({ v: this.v(), at: this.m().chosen()[0], n: this.m().length(), turn: this.m().turn(), on: this.m().mode() === 'chosen' && !!this.v().hex.state() }));
  protected readonly texts = resource({
    params: () => (this.bit().on ? this.bit() : undefined),
    loader: async ({ params: b }) => {
      const all = await b.v.hex.ask<readonly { as: string; text: string; wrong: number }[]>({ do: 'texts', at: b.at, length: Math.min(b.n, 4096) });
      const first = ['utf-8', 'ebcdic-037', 'utf-16le', 'utf-32le', 'windows-1252', 'shift-jis'];
      const some = first.flatMap((as) => all.filter((x) => x.as.toLowerCase() === as));
      return (some.length ? some : all).slice(0, 4);
    },
  });
  private notation(as: string) {
    return resource({ params: () => (this.bit().on ? this.bit() : undefined), loader: ({ params: b }) => b.v.hex.ask<{ text: string }>({ do: 'write', at: b.at, length: Math.min(b.n, 256), as }) });
  }
  protected readonly base64 = this.notation('base64');
  protected readonly carray = this.notation('c');

  protected readonly looked = resource({
    params: () => (this.m().mode() === 'save' ? this.v() : undefined),
    loader: async ({ params: v }) => {
      const [s, c, e] = await Promise.all([v.hex.ask<{ outside: boolean; size: number }>({ do: 'state' }), v.hex.ask<{ checked: boolean; warnings: readonly string[] }>({ do: 'check' }), v.hex.ask<{ is: string | null }>({ do: 'entropy', at: 0, length: 4096 })]);
      const first = this.m().firstSize;
      const good = (text: string, note = ''): { icon: IconName; look: string; text: string; note: string } => ({ icon: 'tick', look: 'grn', text, note });
      const bad = (text: string, note = ''): { icon: IconName; look: string; text: string; note: string } => ({ icon: 'warn', look: 'amb', text, note });
      return [
        s.outside ? bad('Somebody changed the file since you opened it', 'saving asks once more') : good('Nobody changed the file since you opened it'),
        first < 0 || first === s.size ? good('The length stays the same', `${count(s.size)} bytes`) : bad('The length is another one', `${count(first)} became ${count(s.size)} bytes`),
        ...(e.is ? [good(`Its first bytes say: ${e.is}`, 'whether the rest is right is not checked')] : []),
        ...(c.checked ? c.warnings.map((w) => bad(w)) : [bad('Too large to be looked through', 'only what stands above is known')]),
      ];
    },
  });

  constructor() {
    effect(() => {
      const v = this.v();
      untracked(() => void v.session('hex').then(() => {
        const m = HexModel.of(v);
        if (m.firstSize < 0) m.firstSize = v.hex.state()?.size ?? -1;
      }, (e: unknown) => this.problem.set(messageOf(e))));
    });
    effect((clean) => {
      const v = this.v();
      const m = this.m();
      const at = m.at0();
      m.turn();
      if (!v.hex.state()) return;
      const stop = new AbortController();
      clean(() => stop.abort());
      v.hex.ask<Inspected>({ do: 'inspect', at }, undefined, stop.signal).then((r) => !stop.signal.aborted && m.seen.set(r), () => undefined);
    });
    effect(() => {
      const v = this.v();
      const m = this.m();
      const n = m.number();
      const said: Readonly<Record<string, string>> = {
        look: n ? `${plural(n.n, 'byte')} at 0x${hex(m.at0())}: ${n.value ?? ''}` : '',
        chosen: `${plural(m.length(), 'byte')} chosen, 0x${hex(m.chosen()[0])} to 0x${hex(m.chosen()[1])}`,
        find: this.looking() ? 'Looking through the file ..' : this.searched() ? `${plural(m.found().length, 'place')} found` : 'Find',
        change: m.made().length ? `${m.said()} changed, not saved` : 'Nothing is changed yet',
        value: 'Not taken over yet',
        save: 'Nothing is written yet',
      };
      v.tell(said[m.mode()] ?? '', 'hex');
      v.change.set(m.mode() === 'change' || m.mode() === 'value' || m.mode() === 'save');
    });
  }

  protected foot(): string {
    const s = this.v().hex.state();
    const m = this.m();
    switch (m.mode()) {
      case 'chosen': return 'A selection is read, never changed by reading';
      case 'find': return this.looking() ? 'The file is searched piece by piece' : this.searched() ? `The whole file was searched, ${count(s?.size ?? 0)} bytes` : '';
      case 'change': return 'Never saved by itself: a half typed byte must not get into the file';
      case 'value': return 'Every kind of number can be written, in both orders';
      default: return this.never() ?? `${count(s?.size ?? 0)} bytes, only looked at`;
    }
  }
  protected moved(e: { readonly at: number; readonly more: boolean }): void {
    const m = this.m();
    if (e.more) {
      if (m.from() === null) m.from.set(m.at());
      m.at.set(e.at);
    } else m.go(e.at, 1, false);
    if (m.mode() === 'look' || m.mode() === 'chosen') m.mode.set(m.length() > 1 ? 'chosen' : 'look');
  }
  protected goTo(s: string): void {
    const at = place(s);
    const size = this.v().hex.state()?.size ?? 0;
    if (at === null || at >= size) this.shell.say(at === null ? 'An address is written as 0x30 or as 48' : `The file ends at 0x${hex(Math.max(0, size - 1))}`);
    else this.m().go(at);
  }
  protected step(way: number): void {
    const m = this.m();
    m.go(Math.max(0, Math.min((this.v().hex.state()?.size ?? 1) - 1, m.at0() + way * this.wide())), 1, false);
  }
  protected take(type: string, big: boolean, own: boolean): void {
    this.m().type.set(type);
    if (!own) this.m().big.set(big);
  }
  protected async write(): Promise<void> {
    if (!(await this.v().write(this.v().hex, 'hex'))) return;
    this.m().from.set(null);
    this.m().mode.set('change');
    this.grid()?.nativeElement.focus();
  }
  private readonly grid = viewChild<unknown, ElementRef<HTMLElement>>(Bytes, { read: ElementRef });
  protected async typed(e: { readonly at: number; readonly hex: string }): Promise<void> {
    const m = this.m();
    const size = this.v().hex.state()?.size ?? 0;
    const gone = !e.hex;
    await this.shell.try(() => m.change(this.v(), e.at, e.hex, gone || (!m.insert() && e.at < size) ? 1 : 0, m.insert()));
    if (!gone) m.go(m.insert() ? e.at + 1 : Math.min(size - 1, e.at + 1), 1, false);
  }
  protected undo(back: boolean): void {
    void this.shell.try(() => this.m().undo(this.v(), back));
  }
  protected async away(): Promise<void> {
    const m = this.m();
    await this.shell.try(() => this.v().throwAway(this.v().hex, 'hex'));
    m.made.set([]);
    m.undone.set([]);
    m.turn.update((t) => t + 1);
    m.mode.set('look');
  }
  protected async save(): Promise<void> {
    const m = this.m();
    if (!(await this.v().save(this.v().hex))) return;
    m.made.set([]);
    m.undone.set([]);
    m.firstSize = this.v().hex.state()?.size ?? -1;
    m.turn.update((t) => t + 1);
    m.mode.set('look');
  }
  protected signs(h: string): string {
    return (h.match(/../g) ?? []).map((x) => (parseInt(x, 16) >= 32 && parseInt(x, 16) < 127 ? String.fromCharCode(parseInt(x, 16)) : '.')).join('');
  }

  // ---- finding
  protected async find(): Promise<void> {
    const m = this.m();
    const text = this.text().trim();
    if (!text) return;
    this.stop();
    const stop = new AbortController();
    this.looking.set(stop);
    m.found.set([]);
    m.foundNow.set(0);
    const order = /^(u8|i8|u?leb128)$/.test(this.kind()) ? '' : m.big() ? 'be' : 'le';
    const what = this.want() === 'bytes' ? { pattern: text } : this.want() === 'text' ? { text: this.text(), as: m.letters() } : { value: text, type: this.kind() + order };
    try {
      if (this.want() === 'bytes') m.foundWide.set(Math.max(1, Math.ceil(text.replace(/\s/g, '').length / 2)));
      else m.foundWide.set((await this.v().hex.ask<{ n: number }>({ do: 'make', ...what })).n);
      let at: number | null = 0;
      while (at !== null && !stop.signal.aborted && m.found().length < 1000) {
        const r: { at: number | null; next: number | null } = await this.v().hex.ask({ do: 'find', at, ...what }, undefined, stop.signal);
        if (r.at !== null) {
          const hit = r.at;
          m.found.update((f) => [...f, hit]);
          if (m.found().length === 1) m.go(hit, m.foundWide());
          at = hit + 1;
        } else at = r.next;
      }
      this.searched.set(text);
    } catch (e) {
      if (!stop.signal.aborted) this.shell.fail(e);
    } finally {
      if (this.looking() === stop) this.looking.set(null);
    }
  }
  protected stop(): void {
    this.looking()?.abort();
    this.looking.set(null);
  }
  protected hit(way: number): void {
    const m = this.m();
    const n = m.found().length;
    m.foundNow.set((m.foundNow() + way + n) % n);
    m.go(m.found()[m.foundNow()]!, m.foundWide());
  }
  protected async findSame(): Promise<void> {
    const m = this.m();
    if (m.length() > 256) return this.shell.say('Up to 256 bytes can be looked for');
    const r = await this.shell.try(() => this.v().hex.ask<{ text: string }>({ do: 'write', at: m.chosen()[0], length: m.length(), as: 'hex-spaced' }));
    if (!r) return;
    this.want.set('bytes');
    this.text.set(r.text);
    m.mode.set('find');
    await this.find();
  }
  protected copyAs(e: MouseEvent): void {
    const m = this.m();
    this.shell.menu(e, NOTATIONS.map(([as, label]) => ({
      label,
      run: () => this.shell.try(async () => {
        await copyText((await this.v().hex.ask<{ text: string }>({ do: 'write', at: m.chosen()[0], length: m.length(), as })).text);
        this.shell.say('Copied');
      }),
    })));
  }
  protected key(e: KeyboardEvent): void {
    const m = this.m();
    const k = e.key.toLowerCase();
    if (e.key === 'Escape' && m.mode() !== 'look') m.mode.set(m.made().length ? 'change' : 'look');
    else if (!(e.ctrlKey || e.metaKey)) return;
    else if (k === 'f') m.mode.set('find');
    else if (k === 'z' || k === 'y') this.undo(k === 'z' && !e.shiftKey);
    else if (k === 's' && m.made().length) m.mode.set('save');
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
