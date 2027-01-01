import { Component, computed, effect, inject, input, linkedSignal, resource, signal, viewChild } from '@angular/core';
import { TYPES, asText, count, ending, kindOf, moment, plural, size, utf8 } from '../data';
import { Shell } from '../frame/shell';
import { Path, Pick, Seg } from '../ui/parts';
import { Blocks, Tree } from '../view/md-draw';
import { hex } from '../view/hex-model';
import type { DataState } from '../view/viewed';
import { nameOf } from '../wire/link';
import { NOW } from './family';
import type { VersionsPlace } from './place';
import { TwoTexts } from './two-texts';

type Look = 'words' | 'source' | 'drawn' | 'beside' | 'turn' | 'bytes';
const MOST = 20_000_000;
const ROW = 8;
const ROWS = 20_000;

/** Markdown of any version, drawn by the engine. */
@Component({
  selector: 'v-md-read',
  imports: [Blocks],
  template: `
    @if (tree.error(); as e) {
      <p class="amb">{{ e.message }}</p>
    } @else if (tree.value(); as t) {
      <v-blocks [of]="t.blocks" />
      @if (t.notes.length) {
        <v-blocks [of]="t.notes" />
      }
    }
  `,
})
class MdRead {
  readonly f = input.required<VersionsPlace>();
  readonly inside = input.required<string>();
  protected readonly tree = resource({
    params: () => ({ at: this.f().place, inside: this.inside() }),
    loader: async ({ params: p }) => {
      const link = this.f().link;
      const v = await link.viewOpen({ at: p.at, inside: p.inside, kind: 'markdown' });
      try {
        return await link.view<Tree>(v.view, { do: 'tree' });
      } finally {
        await link.viewClose(v.view, true).catch(() => undefined);
      }
    },
  });
}

/** One file as it was in two versions: as text, drawn, as a picture, or byte by byte. */
@Component({
  selector: 'v-ver-two',
  imports: [Path, Pick, Seg, TwoTexts, MdRead],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="view-head"><v-path [of]="ways()" />
      @if (looks().length > 1) {
        <v-seg name="How to look" [of]="looks()" [width]="104" [(value)]="look" />
      }
    </div>
    <div class="view-main">
      <div class="two" [style]="'flex: none; margin-bottom: 10px'">
        <div class="line" [style]="'margin: 0'"><v-pick name="The older one" [of]="versions()" [(value)]="a" /><span class="mut">{{ when(a()) }}</span></div>
        <div class="line" [style]="'margin: 0'"><v-pick name="The newer one" [of]="withNow()" [(value)]="b" /><span class="mut">{{ when(b()) }}</span></div>
      </div>
      @if (both.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else if (both.value(); as v) {
        @switch (look()) {
          @case ('source') {
            <v-two-texts [style]="'flex: 1; min-height: 0'" [a]="v.ta" [b]="v.tb" [nameA]="f.called(a())" [nameB]="f.called(b())" />
          }
          @case ('words') {
            @if (words.error(); as e) {
              <p class="amb">{{ e.message }}</p>
            } @else if (words.value(); as w) {
              <v-two-texts [style]="'flex: 1; min-height: 0'" [a]="w[0]" [b]="w[1]" [nameA]="f.called(a())" [nameB]="f.called(b())" />
            } @else {
              <p class="wait">Reading ..</p>
            }
          }
          @case ('drawn') {
            <div class="two" [style]="'flex: 1; min-height: 0'"><div class="box pad" [style]="'overflow: auto'"><v-md-read [f]="f" [inside]="f.inside(a(), path())" /></div><div class="box pad" [style]="'overflow: auto'"><v-md-read [f]="f" [inside]="f.inside(b(), path())" /></div></div>
          }
          @case ('beside') {
            <div class="two" [style]="'flex: 1; min-height: 0'">
              @for (s of [0, 1]; track s) {
                <div class="box" [style]="'display: flex; align-items: center; justify-content: center; overflow: hidden; min-height: 0'"><img [src]="urls()[s]" [alt]="s ? 'now' : 'then'" [style]="'max-width: 100%; max-height: 100%'" (load)="sized(s, $event)" /></div>
              }
            </div>
            <table class="plain" [style]="'flex: none; margin-top: 14px'"><thead><tr><th></th><th>{{ f.called(a()) }}</th><th>{{ f.called(b()) }}</th></tr></thead><tbody><tr><td>Size</td><td>{{ wide()[0] }}</td><td>{{ wide()[1] }}</td></tr><tr><td>File</td><td>{{ size(v.a.length) }}</td><td>{{ size(v.b.length) }}</td></tr></tbody></table>
          }
          @case ('turn') {
            <button type="button" class="box" [style]="'display: flex; flex: 1; align-items: center; justify-content: center; overflow: hidden; min-height: 0'" (click)="second.set(!second())"><img [src]="urls()[second() ? 1 : 0]" [alt]="second() ? 'now' : 'then'" [style]="'max-width: 100%; max-height: 100%'" /></button>
            <p class="small" [style]="'flex: none; padding: 10px 0'">{{ f.called(second() ? b() : a()) }}. A click shows the other one.</p>
          }
          @case ('bytes') {
            <div class="two mono" [style]="'flex: 1; min-height: 0; overflow: auto; align-content: start'">
              @for (s of [0, 1]; track s) {
                <table class="plain" [style]="'font: 500 12px/18px var(--mono)'"><thead><tr><th>address</th><th>{{ head }}</th><th>ASCII</th></tr></thead><tbody>
                  @for (r of rows()[s]; track $index) {
                    <tr [attr.data-row]="s ? null : r.at"><td>{{ r.name }}</td><td [style]="'white-space: pre'">@for (c of r.cells; track $index) {<span [class]="c.other ? 'hit' : ''">{{ c.hex }}</span>{{ ' ' }}}</td><td [style]="'white-space: pre'">{{ r.text }}</td></tr>
                  }
                </tbody></table>
              }
            </div>
            <div class="line" [style]="'flex: none; padding: 10px 0'"><button type="button" class="btn" [disabled]="!at()" (click)="at.set(max(0, at() - page))">Bytes before</button><button type="button" class="btn" [disabled]="at() + page >= longest()" (click)="at.set(at() + page)">Bytes after</button><span class="mut">0x{{ hex(at(), 8) }} of {{ count(longest()) }} bytes</span></div>
          }
        }
      } @else {
        <p class="wait">Reading ..</p>
      }
    </div>
    <div class="foot"><span class="said">{{ foot() }}</span>
      @if ((look() === 'source' || look() === 'words') && texts(); as t) {
        <button type="button" class="btn" [disabled]="t.at() < 1" (click)="t.go(-1)">Before</button><button type="button" class="btn" [disabled]="t.at() >= t.count() - 1" (click)="t.go(1)">Next</button>
        @if (b() === NOW && look() === 'source') {
          <button type="button" class="btn" [disabled]="!t.count() || busy()" (click)="line(t)">Take this place from {{ f.called(a()) }} ..</button>
        }
      } @else if (look() === 'bytes') {
        <button type="button" class="btn" [disabled]="place() < 1" (click)="spot(-1)">Before</button><button type="button" class="btn" [disabled]="place() >= spots().length - 1" (click)="spot(1)">Next</button>
        @if (picture()) {
          <button type="button" class="btn main" (click)="look.set('beside')">Look at the picture</button>
        }
      } @else if (picture()) {
        <button type="button" class="btn" (click)="f.save(a(), path())">Take {{ f.called(a()) }} out ..</button>
        @if (!f.one) {
          <button type="button" class="btn main" (click)="f.file(path())">Bring it back ..</button>
        }
      }
      @if (both.hasValue() && both.value().now; as n) {
        @if (!picture() && look() !== 'bytes') {
          <button type="button" class="btn" [class.main]="!f.one" (click)="f.now(n)">Write in the one of now</button>
        }
      }
      @if (f.one && f.find(a()); as v) {
        <button type="button" class="btn main" (click)="f.bring(v)">Go back to {{ f.called(a()) }} ..</button>
      }
    </div>
  `,
})
export class TwoFiles {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  readonly path = input.required<string>();
  readonly from = input.required<number>();
  readonly to = input.required<number>();
  protected readonly NOW = NOW;
  protected readonly a = linkedSignal(() => this.from());
  protected readonly b = linkedSignal(() => this.to());
  protected readonly second = signal(false);
  protected readonly busy = signal(false);
  protected readonly at = signal(0);
  protected readonly place = signal(0);
  protected readonly wide = signal<readonly [string, string]>(['', '']);
  protected readonly page = ROW * 64;
  protected readonly head = '00 01 02 03 04 05 06 07';
  protected readonly max = Math.max;
  protected readonly hex = hex;
  protected readonly size = size;
  protected readonly count = count;
  protected readonly texts = viewChild(TwoTexts);
  protected readonly ways = computed(() => [this.f().name, ...(this.f().one ? [] : this.path().split('/').filter(Boolean))]);
  protected readonly versions = computed(() => this.f().list().map((v) => [v.version, this.f().called(v.version)] as const));
  protected readonly withNow = computed(() => [[NOW, 'Now'] as const, ...this.versions()]);
  protected readonly picture = computed(() => !!TYPES[ending(this.path())]);
  protected readonly both = resource({
    params: () => ({ path: this.path(), a: this.a(), b: this.b(), list: this.f().status() }),
    loader: async ({ params: p, abortSignal }) => {
      const f = this.f();
      const [la, lb] = await Promise.all([f.names(p.a), f.names(p.b)]);
      const [ea, eb] = [la.find((x) => x.path === p.path), lb.find((x) => x.path === p.path)];
      if (!ea) throw new Error(`It is not in "${f.called(p.a)}".`);
      if (!eb) throw new Error(p.b === NOW ? 'It is not there any more.' : `It is not in "${f.called(p.b)}".`);
      if (ea.size + eb.size > MOST) throw new Error(`${this.same(p.a, p.b, ea.size, eb.size)} They are too large to stand beside each other here: ${size(ea.size)} and ${size(eb.size)}.`);
      const [a, b] = await Promise.all([f.bytesOf(p.a, p.path, abortSignal), f.bytesOf(p.b, p.path, abortSignal)]);
      const text = !this.picture() && !this.reads() && !a.includes(0) && !b.includes(0);
      return { a, b, text, ta: text ? asText(a) : '', tb: text ? asText(b) : '', now: p.b === NOW ? eb : null };
    },
  });
  /** Of large files only what is known without reading them. */
  private same(a: number, b: number, sa: number, sb: number): string {
    const f = this.f();
    const sum = (v: number): string | undefined => (v === NOW ? (f.status()?.changed ? undefined : f.newest()?.sha256) : f.find(v)?.sha256);
    const [x, y] = [sum(a), sum(b)];
    if (sa !== sb || (x && y && x !== y) || (b === NOW && f.status()?.changed && a === f.newest()?.version)) return 'They are different.';
    return x && x === y ? 'They are the same, byte for byte.' : 'They have the same size.';
  }
  private readonly text = computed(() => this.both.hasValue() && this.both.value().text);
  protected readonly looks = computed<readonly (readonly [Look, string])[]>(() => (this.picture() ? [['beside', 'Beside'], ['turn', 'One, then other'], ['bytes', 'Bytes']] : !this.text() ? [...(this.reads() ? [['words', this.reads() === 'data' ? 'Rows' : 'Words'] as const] : []), ['bytes', 'Bytes']] : kindOf(this.path()) === 'markdown' ? [['source', 'Source'], ['drawn', 'Drawn'], ['bytes', 'Bytes']] : [['source', 'Text'], ['bytes', 'Bytes']]));
  /** What of it can be read as words although it is no text. */
  private readonly reads = computed(() => ({ docx: 'docx', pdf: 'pdf', xlsx: 'data', xlsm: 'data', parquet: 'data' } as const)[ending(this.path())]);
  protected readonly words = resource({
    params: () => (this.look() === 'words' && this.both.hasValue() ? { a: this.a(), b: this.b(), kind: this.reads()! } : undefined),
    loader: ({ params: p }) => Promise.all([this.wordsOf(p.a, p.kind), this.wordsOf(p.b, p.kind)]),
  });
  private async wordsOf(version: number, kind: 'docx' | 'pdf' | 'data'): Promise<string> {
    const { link, place } = this.f();
    const v = await link.viewOpen<DataState>({ at: place, inside: this.f().inside(version, this.path()) || undefined, kind });
    try {
      if (kind !== 'data') return (await link.view<{ text: string }>(v.view, { do: 'text' })).text;
      if (v.state.rows > ROWS) throw new Error(`It has ${count(v.state.rows)} rows. Up to ${count(ROWS)} are compared here.`);
      const out = [v.state.columns.map((c) => c.name).join('  |  ')];
      for (let at = 0; at < v.state.rows; at += 500) for (const r of (await link.view<{ rows: readonly (readonly unknown[])[] }>(v.view, { do: 'rows', at, count: 500 })).rows) out.push(r.map((c) => (c === null || c === undefined ? '' : String(c))).join('  |  '));
      return out.join('\n');
    } finally {
      await link.viewClose(v.view, true).catch(() => undefined);
    }
  }
  protected readonly look = linkedSignal<Look>(() => this.looks()[0]![0]);
  protected readonly urls = signal<readonly [string, string]>(['', '']);
  protected readonly longest = computed(() => (this.both.hasValue() ? Math.max(this.both.value().a.length, this.both.value().b.length) : 0));
  /** Runs of bytes that differ at the same address: [from, to]. */
  protected readonly spots = computed<readonly (readonly [number, number])[]>(() => {
    if (!this.both.hasValue()) return [];
    const { a, b } = this.both.value();
    const out: [number, number][] = [];
    for (let k = 0; k < this.longest() && out.length < 100_000; k++) {
      if (a[k] === b[k]) continue;
      const last = out.at(-1);
      if (last && last[1] === k - 1) last[1] = k;
      else out.push([k, k]);
    }
    return out;
  });
  protected readonly rows = computed(() => {
    const v = this.both.hasValue() ? this.both.value() : null;
    return (v ? [v.a, v.b] : []).map((mine, s) => {
      const other = s ? v!.a : v!.b;
      const out = [];
      for (let at = this.at(); at < Math.min(this.at() + this.page, this.longest()); at += ROW) {
        const cells = Array.from({ length: ROW }, (_, k) => ({ hex: at + k < mine.length ? hex(mine[at + k]!) : '  ', other: mine[at + k] !== other[at + k] }));
        out.push({ at, name: hex(at, 8), cells, text: Array.from(mine.subarray(at, at + ROW), (c) => (c > 31 && c < 127 ? String.fromCharCode(c) : '.')).join('') });
      }
      return out;
    });
  });
  protected readonly foot = computed(() => {
    if (!this.both.hasValue()) return '';
    const { a, b } = this.both.value();
    if (this.look() === 'source' || this.look() === 'words') {
      const t = this.texts();
      return t?.count() ? `≠ changed, + new, − gone. Difference ${t.at() + 1} of ${t.count()}` : 'Nothing is different';
    }
    if (this.look() !== 'bytes') return this.picture() ? (this.spots().length ? 'They are different. Vcol does not say where in the picture' : 'They are the same, byte for byte') : 'Both are only read';
    const s = this.spots()[this.place()];
    if (!s) return 'All bytes are the same';
    return `0x${hex(s[0])} to 0x${hex(s[1])}, place ${this.place() + 1} of ${count(this.spots().length)}. ${a.length === b.length ? `Both have ${count(a.length)} bytes` : `${count(a.length)} and ${count(b.length)} bytes`}`;
  });
  constructor() {
    effect((clean) => {
      const v = this.both.hasValue() ? this.both.value() : null;
      if (!v || !this.picture()) return;
      const type = TYPES[ending(this.path())];
      const urls = [URL.createObjectURL(new Blob([v.a], { type })), URL.createObjectURL(new Blob([v.b], { type }))] as const;
      this.urls.set(urls);
      clean(() => urls.forEach((u) => URL.revokeObjectURL(u)));
    });
    effect(() => {
      if (!this.both.hasValue()) return;
      const n = nameOf(this.path());
      const t = this.look() === 'source' || this.look() === 'words' ? this.texts() : null;
      this.f().use.status.set(t ? `${n}: ${plural(t.count(), 'place')} ${t.count() === 1 ? 'is' : 'are'} different` : this.picture() && this.look() !== 'bytes' ? `${n}: ${this.spots().length ? 'another picture' : 'the same picture'}` : `${n}: ${count(this.spots().reduce((x, s) => x + s[1] - s[0] + 1, 0))} bytes are different`);
    });
  }
  protected when(v: number): string {
    const l = this.f().find(v);
    const s = this.both.hasValue() ? size((v === this.a() ? this.both.value().a : this.both.value().b).length) : '';
    return [l ? moment(l.time) : '', l?.author, s].filter(Boolean).join(', ');
  }
  protected sized(s: number, e: Event): void {
    const i = e.target as HTMLImageElement;
    const t = `${count(i.naturalWidth)} x ${count(i.naturalHeight)}`;
    this.wide.update((w) => (s ? [w[0], t] : [t, w[1]]));
  }
  protected spot(way: number): void {
    this.place.update((n) => n + way);
    const s = this.spots()[this.place()];
    if (s) this.at.set(Math.floor(s[0] / this.page) * this.page);
  }
  protected async line(t: TwoTexts): Promise<void> {
    this.busy.set(true);
    if (await this.f().write(this.path(), utf8(t.asBefore()))) this.shell.say(`The place is as in "${this.f().called(this.a())}" again`);
    this.busy.set(false);
  }
}
