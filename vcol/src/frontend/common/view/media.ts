import { Component, ElementRef, computed, effect, inject, input, signal, untracked, viewChild } from '@angular/core';
import { TYPES, count, ending, length, percent, size } from '../data';
import { Shell } from '../frame/shell';
import { Icon } from '../ui/icon';
import { Kv, Meter, Pick, Seg } from '../ui/parts';
import { VcolError, messageOf } from '../wire/connection';
import { Link } from '../wire/link';
import { Allow } from './other';
import { Outside, Viewed } from './viewed';

interface Info {
  readonly format: string;
  readonly about?: string;
  readonly ms?: number;
  readonly bytes?: number;
  readonly rate?: number;
  readonly tags?: Readonly<Record<string, string>>;
  readonly streams: readonly { readonly index: number; readonly kind: string; readonly codec?: string; readonly w?: number; readonly h?: number; readonly fps?: number; readonly pixels?: string; readonly sound?: number; readonly channels?: number; readonly layout?: string; readonly rate?: number; readonly cover?: boolean }[];
  readonly chapters?: readonly { readonly from: number; readonly to: number; readonly title: string }[];
}
export class MediaModel {
  readonly info = signal<Info | null>(null);
  readonly wide = signal(0);
  readonly high = signal(0);
  readonly at = signal(0);
  readonly ms = signal(0);
  readonly go = signal(-1);
  readonly made = signal('');
  private static readonly all = new WeakMap<Viewed, MediaModel>();
  static of(v: Viewed): MediaModel {
    let m = MediaModel.all.get(v);
    if (!m) MediaModel.all.set(v, (m = new MediaModel()));
    return m;
  }
}
const MIME: Readonly<Record<string, string>> = { ...TYPES, svg: 'image/svg+xml', mp3: 'audio/mpeg', flac: 'audio/flac', wav: 'audio/wav', ogg: 'audio/ogg', oga: 'audio/ogg', opus: 'audio/ogg', m4a: 'audio/mp4', aac: 'audio/aac', webm: 'video/webm', mp4: 'video/mp4', m4v: 'video/mp4', ogv: 'video/ogg', mov: 'video/quicktime' };
/** Up to here a page holds a file whole; the wire has no way to read a film from its middle. */
const MOST = 1 << 29;

/** Pictures, sound and film. The browser shows what it can; the rest goes through the ffmpeg of the person, when that is switched on. */
@Component({
  selector: 'v-media',
  imports: [Icon, Pick, Seg, Meter, Allow],
  host: { class: 'sheet' },
  template: `
    @if (need() && !need()!.on) {
      <v-allow [v]="v()" of="ffmpeg" [state]="need()" (allowed)="copy()" />
    } @else if (making()) {
      <div class="view-main">
        <div class="desk mid">
          <div class="question">
            <h2 [style]="'margin: 0'">A copy is made that this browser can show</h2>
            <p class="mut gap">{{ m().info()?.ms ? of(done()) + ' of ' + of(m().info()!.ms!) + ' are done' : 'That can take a while' }}</p>
            <div class="line gap"><v-meter [style]="'flex: 1'" name="Copy" [part]="done()" [all]="m().info()?.ms || 1" /><span class="half">{{ part() }}</span></div>
            <div class="line gap"><button type="button" class="btn" (click)="stop.abort()">Stop</button><button type="button" class="btn" (click)="v().openIn.set(true)">Open in another program</button></div>
          </div>
        </div>
      </div>
      <div class="foot"><span class="said">You can go on working, the file itself stays as it is</span></div>
    } @else if (problem()) {
      <p class="wait lines">{{ problem() }}</p>
    } @else if (v().kind() === 'picture') {
      <div class="view-bar">
        @if (v().keeper.beside; as b) {
          <button type="button" class="sq" aria-label="Picture before" (click)="b(v(), -1)"><v-icon name="prev" /></button>
          <button type="button" class="sq" aria-label="Next picture" (click)="b(v(), 1)"><v-icon name="next" /></button>
          <span class="mut">{{ v().keeper.which?.(v()) }}</span>
        }
        <v-pick name="Size" [of]="zooms" [(value)]="zoom" />
        <v-seg name="What is behind it" [of]="[['light', 'Light'], ['dark', 'Dark'], ['checked', 'Checked']]" [width]="72" [(value)]="behind" />
        <span class="small">what is behind it</span>
        <span [style]="'flex: 1'"></span>
        <button type="button" class="btn" (click)="whole()">Whole screen</button>
      </div>
      <div class="view-main">
        <div #stage class="desk" [class.mid]="!zoom()" [class.checked]="behind() === 'checked'" [style.background]="behind() === 'dark' ? '#16181b' : behind() === 'light' ? '#ffffff' : null">
          @if (url()) {
            <img [src]="url()" [alt]="v().name" [style.width.px]="zoom() ? zoom() * m().wide() : null" [style.max-width.%]="zoom() ? null : 100" [style.max-height.%]="zoom() ? null : 100" [style]="'margin: auto'" (load)="seen($event)" (error)="cannot()" />
          }
        </div>
      </div>
      <div class="foot"><span class="said">{{ m().made() ? 'Shown as a copy that ffmpeg made' : 'Shown as it is in the file' }}</span><button type="button" class="btn" (click)="saveAs()">Save as ..</button><button type="button" class="btn main" (click)="v().openIn.set(true)">Open in ..</button></div>
    } @else {
      <div #stage class="view-main">
        @if (v().kind() === 'film') {
          <div class="film"><video #play [src]="url() || null" playsinline (loadedmetadata)="ready($event)" (timeupdate)="m().at.set(1000 * $any($event.target).currentTime)" (play)="runs.set(true)" (pause)="runs.set(false)" (click)="turn()" (error)="cannot()"></video></div>
        } @else {
          <audio #play [src]="url() || null" (loadedmetadata)="ready($event)" (timeupdate)="m().at.set(1000 * $any($event.target).currentTime)" (play)="runs.set(true)" (pause)="runs.set(false)" (error)="cannot()"></audio>
          <div class="desk" [style]="'flex: none; height: 250px; padding: 16px 20px; overflow: hidden; cursor: pointer'" (click)="press($event)">
            <svg viewBox="0 -1 1000 2" preserveAspectRatio="none" [style]="'width: 100%; height: 100%'" role="img" aria-label="How loud it is">
              <path [attr.d]="heard()" stroke="var(--blu)" vector-effect="non-scaling-stroke" /><path [attr.d]="rest()" stroke="var(--icon)" vector-effect="non-scaling-stroke" />
              <line [attr.x1]="place()" [attr.x2]="place()" y1="-1" y2="1" stroke="var(--ink)" vector-effect="non-scaling-stroke" />
            </svg>
          </div>
        }
        <div class="player">
          <button type="button" class="sq main" [attr.aria-label]="runs() ? 'Stop here' : 'Play'" (click)="turn()"><v-icon [name]="runs() ? 'pause' : 'play'" /></button>
          <button type="button" class="sq" aria-label="10 seconds back" (click)="jump(m().at() - 10000)"><v-icon name="prev" /></button>
          <button type="button" class="sq" aria-label="10 seconds on" (click)="jump(m().at() + 10000)"><v-icon name="next" /></button>
          <span class="mono">{{ of(m().at()) }}</span><span class="mut">of {{ of(m().ms()) }}</span>
          <input #t type="range" min="0" max="1000" aria-label="Place" [value]="place()" (input)="jump((+t.value * m().ms()) / 1000)" />
          <v-icon name="sound" /><input #l class="loud" type="range" min="0" max="100" aria-label="Loudness" [value]="100" (input)="loud(+l.value)" />
          <v-pick name="Speed" [of]="speeds" [value]="speed()" (valueChange)="fast($event)" />
          @if (v().kind() === 'film') {
            <button type="button" class="btn" (click)="whole()">Large</button>
          }
        </div>
        @if (v().kind() === 'film' && frames().length) {
          <div class="strip">
            @for (f of frames(); track f.ms) {
              <button type="button" [class.on]="m().at() >= f.ms && m().at() < f.ms + step()" [attr.aria-label]="'To ' + of(f.ms)" (click)="jump(f.ms)"><img [src]="f.url" alt="" /></button>
            }
          </div>
          <span class="small">Click one to go there</span>
        }
        @if (m().info()?.chapters?.length) {
          <h2 [style]="'margin-top: 20px'">Parts</h2>
          <div [style]="'overflow: auto'">
            <table class="plain">
              <tbody>
                @for (c of m().info()!.chapters!; track $index) {
                  <tr [style.background]="m().at() >= c.from && m().at() < c.to ? 'var(--cho)' : null" [style]="'cursor: pointer'" (click)="jump(c.from)"><td class="mono mut" [style]="'width: 90px'">{{ of(c.from) }}</td><td>{{ c.title }}</td><td class="mut" [style]="'text-align: right'">{{ of(c.to - c.from) }}</td></tr>
                }
              </tbody>
            </table>
          </div>
        }
      </div>
      <div class="foot"><span class="said">{{ m().made() ? 'A private copy is played, the file itself stays as it is' : 'The browser plays it, nothing was changed' }}</span><button type="button" class="btn" (click)="saveAs()">Save as ..</button><button type="button" class="btn main" (click)="v().openIn.set(true)">Open in ..</button></div>
    }
  `,
})
export class Media {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => MediaModel.of(this.v()));
  protected readonly url = signal('');
  protected readonly problem = signal('');
  protected readonly need = signal<Outside | null>(null);
  protected readonly making = signal(false);
  protected readonly done = signal(0);
  protected readonly part = computed(() => percent(this.done(), this.m().info()?.ms ?? 0));
  protected readonly runs = signal(false);
  protected readonly speed = signal(1);
  protected readonly speeds = [0.5, 0.75, 1, 1.25, 1.5, 2].map((s) => [s, `${s} x`] as const);
  protected readonly zoom = signal(0);
  protected readonly zooms = [[0, 'fits'], ...[0.25, 0.5, 1, 2, 4].map((z) => [z, `${100 * z} %`] as const)] as readonly (readonly [number, string])[];
  protected readonly behind = signal<'light' | 'dark' | 'checked'>('light');
  protected readonly peaks = signal<readonly (readonly [number, number])[]>([]);
  protected readonly frames = signal<readonly { readonly ms: number; readonly url: string }[]>([]);
  protected readonly step = signal(15000);
  protected readonly of = length;
  protected readonly place = computed(() => (this.m().ms() ? (1000 * this.m().at()) / this.m().ms() : 0));
  protected readonly heard = computed(() => this.wave(true));
  protected readonly rest = computed(() => this.wave(false));
  protected stop = new AbortController();
  private readonly stage = viewChild<ElementRef<HTMLElement>>('stage');
  private readonly play = viewChild<ElementRef<HTMLMediaElement>>('play');

  constructor() {
    effect(() => {
      const v = this.v();
      untracked(() => void this.load(v));
    });
    effect(() => {
      const v = this.v();
      const m = this.m();
      if (this.making()) v.status.set(`Copy for the browser: ${this.part() || 'it is being made'}`);
      else if (v.kind() === 'picture') v.status.set(m.wide() ? `${v.name}: ${count(m.wide())} x ${count(m.high())}` : v.name);
      else v.status.set(`${v.name}${this.runs() ? ' plays' : ''}`);
    });
  }
  private async load(v: Viewed): Promise<void> {
    void this.about(v);
    const type = MIME[ending(v.name)];
    if (!type) return this.cannot();
    try {
      const bytes = await v.whole(MOST);
      this.show(v, bytes, type);
    } catch (e) {
      this.problem.set(messageOf(e));
    }
  }
  private show(v: Viewed, bytes: Uint8Array<ArrayBuffer>, type: string): void {
    const url = URL.createObjectURL(new Blob([bytes], { type }));
    v.ends.push(() => URL.revokeObjectURL(url));
    this.url.set(url);
  }
  /** What only ffmpeg knows: title, parts, the drawing. Without it all else still works. */
  private async about(v: Viewed): Promise<void> {
    if (v.inside) return;
    const s = await v.program('ffmpeg').catch(() => null);
    if (!s?.on) return;
    const i = await this.link.outside<Info>('ffmpeg', 'info', { at: v.place }).catch(() => null);
    this.m().info.set(i);
    if (i?.ms && !this.m().ms()) this.m().ms.set(i.ms);
    if (v.kind() === 'sound') this.peaks.set((await this.link.outside<{ peaks: readonly (readonly [number, number])[] }>('ffmpeg', 'wave', { at: v.place, ask: { columns: 1000 } }).catch(() => null))?.peaks ?? []);
    if (v.kind() === 'film' && i?.ms) {
      const step = i.ms / 9;
      this.step.set(step);
      for (let k = 0; k < 9 && v.ready(); k++) {
        const c = await this.link.outside<{ copy: string; bytes: number }>('ffmpeg', 'frame', { at: v.place, ask: { at_ms: Math.round(k * step), width: 200 } }).catch(() => null);
        if (!c) return;
        const url = URL.createObjectURL(new Blob([await this.link.copyBytes('ffmpeg', c.copy, c.bytes)], { type: 'image/png' }));
        v.ends.push(() => URL.revokeObjectURL(url));
        void this.link.outside('ffmpeg', 'close', { copy: c.copy }).catch(() => undefined);
        this.frames.update((f) => [...f, { ms: Math.round(k * step), url }]);
      }
    }
  }
  /** The browser does not know this kind. */
  protected async cannot(): Promise<void> {
    const v = this.v();
    if (this.m().made()) return this.problem.set('The copy cannot be shown either.');
    if (v.inside) return this.problem.set('This browser cannot show this kind. ffmpeg gets only files that lie on the disk: take it out, or open it in another program.');
    const s = await this.shell.try(() => v.program('ffmpeg'));
    if (!s) return;
    this.need.set(s);
    v.other.set({ ...s, of: 'ffmpeg' });
    if (s.on) await this.copy();
    else v.status.set('ffmpeg is not switched on');
  }
  protected async copy(): Promise<void> {
    const v = this.v();
    this.need.set(null);
    v.other.set(null);
    this.making.set(true);
    try {
      this.stop = new AbortController();
      const c = await this.shell.job(v.keeper.app, `A copy of ${v.name} to look at`, async (stop) => {
        stop.addEventListener('abort', () => this.stop.abort());
        return this.link.outside<{ copy: string; to: string; bytes: number }>('ffmpeg', 'look', { at: v.place, stop: this.stop.signal });
      });
      v.ends.push(() => void this.link.outside('ffmpeg', 'close', { copy: c.copy }).catch(() => undefined));
      if (c.bytes > MOST) throw new Error('The copy is too large to be shown in the page. Open the film in another program.');
      this.m().made.set(c.to);
      this.show(v, await this.link.copyBytes('ffmpeg', c.copy, c.bytes), MIME[c.to] ?? 'application/octet-stream');
    } catch (e) {
      this.problem.set(e instanceof VcolError && e.quiet ? 'It was stopped.' : messageOf(e));
    } finally {
      this.making.set(false);
    }
  }
  protected async saveAs(): Promise<void> {
    const v = this.v();
    if (v.inside) return void v.keeper.takeOut?.(v);
    const s = await this.shell.try(() => v.program('ffmpeg'));
    if (!s) return;
    if (s.on) v.saveAs.set(true);
    else {
      this.need.set(s);
      v.other.set({ ...s, of: 'ffmpeg' });
    }
  }
  protected seen(e: Event): void {
    const i = e.target as HTMLImageElement;
    this.m().wide.set(i.naturalWidth);
    this.m().high.set(i.naturalHeight);
  }
  protected ready(e: Event): void {
    const p = e.target as HTMLMediaElement;
    if (Number.isFinite(p.duration)) this.m().ms.set(1000 * p.duration);
    if (p instanceof HTMLVideoElement) {
      this.m().wide.set(p.videoWidth);
      this.m().high.set(p.videoHeight);
    }
  }
  protected turn(): void {
    const p = this.play()?.nativeElement;
    if (p) void (p.paused ? p.play().catch((e: unknown) => this.shell.fail(e)) : p.pause());
  }
  protected jump(ms: number): void {
    const p = this.play()?.nativeElement;
    if (p) p.currentTime = Math.max(0, Math.min(this.m().ms(), ms)) / 1000;
  }
  protected press(e: MouseEvent): void {
    const b = (e.currentTarget as HTMLElement).getBoundingClientRect();
    this.jump(((e.clientX - b.left - 20) / (b.width - 40)) * this.m().ms());
  }
  protected loud(n: number): void {
    const p = this.play()?.nativeElement;
    if (p) p.volume = n / 100;
  }
  protected fast(n: number): void {
    this.speed.set(n);
    const p = this.play()?.nativeElement;
    if (p) p.playbackRate = n;
  }
  protected whole(): void {
    void this.stage()?.nativeElement.requestFullscreen().catch(() => undefined);
  }
  private wave(heard: boolean): string {
    const at = this.place();
    return this.peaks().map(([a, b], k) => (k < at === heard ? `M${k},${-b / 32768}V${-a / 32768 + 0.004}` : '')).join('');
  }
}

@Component({
  selector: 'v-media-side',
  imports: [Kv],
  template: `
    <section class="part"><v-kv [of]="facts()" /></section>
    @if (picture(); as p) {
      <section class="part"><h3>Picture</h3><v-kv [of]="p" /></section>
    }
    @if (sound(); as s) {
      <section class="part"><h3>Sound</h3><v-kv [of]="s" /></section>
    }
    @if (v().kind() === 'picture') {
      <section class="part"><h3>Place and camera</h3><p class="small">A picture can say where and with what it was taken. "Save as .." can leave that out.</p></section>
      <section class="part"><h3>Shown by the browser</h3><p class="small">JPEG, PNG, GIF, WebP, AVIF, SVG, BMP. Of HEIC, TIFF, PSD, EXR, JXL ffmpeg makes a copy.</p></section>
    } @else {
      <section class="part"><h3>Without ffmpeg</h3><p class="small">It still plays when the browser knows the kind. Only the drawing, the titles and the parts are missing.</p></section>
    }
  `,
})
export class MediaSide {
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => MediaModel.of(this.v()));
  protected readonly facts = computed(() => {
    const v = this.v();
    const m = this.m();
    const t = m.info()?.tags ?? {};
    const tag = (k: string): string => t[k] ?? t[k.toUpperCase()] ?? '';
    return [
      ...(tag('title') ? [['Title', tag('title')] as const] : []), ...(tag('artist') ? [['By', tag('artist')] as const] : []), ...(tag('date') ? [['Year', tag('date')] as const] : []),
      ['Kind', (m.info()?.about ?? ending(v.name).toUpperCase())] as const,
      ...(m.wide() ? [['Size', `${count(m.wide())} x ${count(m.high())}`] as const] : []), ...(m.ms() ? [['Length', length(m.ms())] as const] : []), ['File', size(v.bytes)] as const,
    ];
  });
  protected readonly picture = computed(() => {
    const s = this.v().kind() === 'film' ? this.m().info()?.streams.find((x) => x.kind === 'video' && !x.cover) : null;
    return s ? ([['Packed with', s.codec ?? '-'], ['Size', `${count(s.w ?? 0)} x ${count(s.h ?? 0)}`], ['Pictures', s.fps ? `${s.fps} a second` : '-']] as const) : null;
  });
  protected readonly sound = computed(() => {
    const s = this.m().info()?.streams.find((x) => x.kind === 'audio');
    return s ? ([['Packed with', s.codec ?? '-'], ['Channels', `${s.channels ?? '-'}${s.layout ? `, ${s.layout}` : ''}`], ['Samples', s.sound ? `${count(s.sound)} a second` : '-'], ['Rate', s.rate ? `${count(s.rate / 1000)} kbit a second` : '-']] as const) : null;
  });
}
