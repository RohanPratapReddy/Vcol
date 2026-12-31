import { Component, computed, effect, inject, input, linkedSignal, resource, signal, viewChild } from '@angular/core';
import { TYPES, asText, count, ending, kindOf, plural, said, size, utf8 } from '../data';
import { Shell } from '../frame/shell';
import { Path, Pick, Seg } from '../ui/parts';
import { Blocks, Tree } from '../view/md-draw';
import { hex } from '../view/hex-model';
import { nameOf } from '../wire/link';
import { NOW } from './family';
import type { VersionsPlace } from './place';
import { TwoTexts } from './two-texts';

type Look = 'source' | 'drawn' | 'beside' | 'turn' | 'bytes';
const MOST = 20_000_000;
const ROW = 8;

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
        <div class="line"><v-pick name="The older one" [of]="versions()" [(value)]="a" /><span class="mut">{{ when(a()) }}</span></div>
        <div class="line"><v-pick name="The newer one" [of]="withNow()" [(value)]="b" /><span class="mut">{{ when(b()) }}</span></div>
      </div>
      @if (both.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else if (both.value(); as v) {
        @switch (look()) {
          @case ('source') {
            <v-two-texts [style]="'flex: 1; min-height: 0'" [a]="v.ta" [b]="v.tb" [nameA]="f.called(a())" [nameB]="f.called(b())" />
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
      @if (look() === 'source' && texts(); as t) {
        <button type="button" class="btn" [disabled]="t.at() < 1" (click)="t.go(-1)">Before</button><button type="button" class="btn" [disabled]="t.at() >= t.count() - 1" (click)="t.go(1)">Next</button>
        @if (b() === NOW) {
          <button type="button" class="btn" [disabled]="!t.count() || busy()" (click)="line(t)">Take this place from {{ f.called(a()) }} ..</button>
        }
      } @else if (look() === 'bytes') {
        <button type="button" class="btn" [disabled]="place() < 1" (click)="spot(-1)">Before</button><button type="button" class="btn" [disabled]="place() >= spots().length - 1" (click)="spot(1)">Next</button>
        @if (picture()) {
          <button type="button" class="btn main" (click)="look.set('beside')">Look at the picture</button>
        }
      } @else if (picture()) {
        <button type="button" class="btn" (click)="f.save(a(), path())">Take {{ f.called(a()) }} out ..</button><button type="button" class="btn main" (click)="f.file(path())">Bring it back ..</button>
      }
      @if (both.value()?.now; as n) {
        @if (!picture() && look() !== 'bytes') {
          <button type="button" class="btn main" (click)="f.now(n)">Write in the one of now</button>
        }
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
  protected readonly ways = computed(() => [this.f().name, ...this.path().split('/').filter(Boolean)]);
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
      if (ea.size + eb.size > MOST) throw new Error(`They are too large to stand beside each other: ${size(ea.size)} and ${size(eb.size)}.`);
      const [a, b] = await Promise.all([f.bytesOf(p.a, p.path, abortSignal), f.bytesOf(p.b, p.path, abortSignal)]);
      const text = !this.picture() && !a.includes(0) && !b.includes(0);
      return { a, b, text, ta: text ? asText(a) : '', tb: text ? asText(b) : '', now: p.b === NOW ? eb : null };
    },
  });
  private readonly text = computed(() => this.both.hasValue() && this.both.value().text);
  protected readonly looks = computed<readonly (readonly [Look, string])[]>(() => (this.picture() ? [['beside', 'Beside'], ['turn', 'One, then other'], ['bytes', 'Bytes']] : !this.text() ? [['bytes', 'Bytes']] : kindOf(this.path()) === 'markdown' ? [['source', 'Source'], ['drawn', 'Drawn'], ['bytes', 'Bytes']] : [['source', 'Text'], ['bytes', 'Bytes']]));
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
    if (this.look() === 'source') {
      const t = this.texts();
      return t?.count() ? `≠ changed, + new, − gone. Difference ${t.at() + 1} of ${t.count()}` : 'Nothing is different';
    }
    if (this.look() !== 'bytes') return this.picture() ? 'Vcol shows both. It does not say where in the picture they differ' : 'Both are only read';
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
      const t = this.look() === 'source' ? this.texts() : null;
      this.f().use.status.set(t ? `${n}: ${plural(t.count(), 'place')} ${t.count() === 1 ? 'is' : 'are'} different` : this.picture() && this.look() !== 'bytes' ? `${n}: ${this.spots().length ? 'another picture' : 'the same picture'}` : `${n}: ${count(this.spots().reduce((x, s) => x + s[1] - s[0] + 1, 0))} bytes are different`);
    });
  }
  protected when(v: number): string {
    const l = this.f().find(v);
    return l ? `${said(l.time)}, ${l.author}` : '';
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
