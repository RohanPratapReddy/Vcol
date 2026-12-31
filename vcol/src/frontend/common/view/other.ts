import { Component, computed, effect, inject, input, output, resource, signal, untracked } from '@angular/core';
import { ending, plural } from '../data';
import { Shell } from '../frame/shell';
import { ask } from '../ui/ask';
import { chooseFile } from '../ui/files';
import { Icon } from '../ui/icon';
import { Kv, Meter, Pick, Seg } from '../ui/parts';
import { CODE, VcolError, messageOf } from '../wire/connection';
import { Link, Program, aboveOf, nameOf, under } from '../wire/link';
import { Pdf } from './pdf';
import { Outside, Viewed } from './viewed';

/** The two that show and turn files. Git has a window of its own. */
type Maker = Exclude<Program, 'git'>;
const TELLS: Readonly<Record<Maker, { readonly name: string; readonly what: (n: string) => string; readonly does: string; readonly risks: readonly string[] }>> = {
  office: {
    name: 'LibreOffice',
    what: () => 'Vcol cannot read this file by itself',
    does: 'LibreOffice can. It makes a PDF of the file, only for looking at it, and Vcol shows that.',
    risks: ['It runs as a program of its own, with the rights of your account.', 'Vcol switches macros and links off, but this is no locked box.', 'Open only files from people you trust.', 'Its licence is between you and its makers.'],
  },
  ffmpeg: {
    name: 'ffmpeg',
    what: (n) => `This browser cannot show ${n}`,
    does: 'ffmpeg can make a copy that every browser plays. The file itself stays as it is.',
    risks: ['It runs as a program of its own, with the rights of your account.', 'Some kinds of film and sound are covered by patents. Which of them your ffmpeg knows, and what you do with it, is up to you.', 'Lists that lead to other files or addresses are refused.'],
  },
};

/** Before a program of somebody else is started for the first time. Only the person can switch it on. */
@Component({
  selector: 'v-allow',

  host: { class: 'sheet' },
  template: `
    <div class="view-main">
      <div class="desk mid">
        <div class="question">
          <h2 [style]="'margin: 0'">{{ tells().what(v().name) }}</h2>
          <p class="mut gap">{{ tells().does }}</p>
          <hr />
          @if (state(); as s) {
            <h3>{{ s.found ? 'Found on this computer' : 'Not found on this computer' }}</h3>
            <p class="small">{{ s.found ? 'Nothing was started to find it.' : 'Vcol does not come with it. If it lies in an unusual place, type in a terminal: vcol external link ' + (of() === 'office' ? 'libreoffice' : 'ffmpeg') + ' PATH' }}</p>
            <h3 class="gap">Before you say yes</h3>
            <ul class="mut" [style]="'margin: 8px 0; padding-left: 16px; line-height: 21px'">
              @for (r of tells().risks; track r) {
                <li>{{ r }}</li>
              }
            </ul>
            <label class="tick"><input type="checkbox" [checked]="read()" (change)="read.set(!read())" /><span>I have read this. It may be used for files that I open</span></label>
            <div class="line gap"><button type="button" class="btn" [disabled]="!read() || !s.found" (click)="on()">Switch it on</button><button type="button" class="btn" (click)="v().way.set('hex')">Not now</button></div>
            <p class="small gap">It can be switched off again under Settings, Programs of others.</p>
          }
        </div>
      </div>
    </div>
  `,
})
export class Allow {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  readonly of = input.required<Maker>();
  readonly state = input.required<Outside | null>();
  readonly allowed = output<void>();
  protected readonly tells = computed(() => TELLS[this.of()]);
  protected readonly read = signal(false);
  protected async on(): Promise<void> {
    if (await this.shell.try(() => this.link.outside(this.of(), 'on'))) this.allowed.emit();
  }
}
@Component({
  selector: 'v-allow-side',
  template: `
    <section class="part">
      <h3>You can still</h3>
      <button type="button" class="link" (click)="v().openIn.set(true)">Open in ..</button><div class="mut">with a program you have</div>
      <button type="button" class="link gap" (click)="v().way.set('hex')">Show the bytes</button><div class="mut">as every file</div>
      @if (v().keeper.takeOut; as t) {
        <button type="button" class="link gap" (click)="t(v())">Take it out</button><div class="mut">to a folder</div>
      }
    </section>
    <section class="part"><h3>Who asks here</h3><p class="small">Only you can switch it on, for your account. No file can do it.</p></section>
    <section class="part"><h3>Not from Vcol</h3><p class="small">Vcol does not come with {{ of() === 'office' ? 'LibreOffice' : 'ffmpeg' }} and does not fetch it. It is at {{ of() === 'office' ? 'libreoffice.org' : 'ffmpeg.org' }}.</p></section>
  `,
})
export class AllowSide {
  readonly v = input.required<Viewed>();
  readonly of = input.required<Maker>();
}

/** Slides and older documents, by way of a PDF that LibreOffice makes. */
@Component({
  selector: 'v-office',
  imports: [Allow, Pdf, Meter],
  host: { class: 'sheet' },
  template: `
    @if (problem()) {
      <p class="wait">{{ problem() }}</p>
    } @else if (copy()) {
      <v-pdf [v]="v()" [copied]="copy()" [slides]="v().kind() === 'slides'" />
    } @else if (state() && !state()!.on) {
      <v-allow [v]="v()" of="office" [state]="state()" (allowed)="begin()" />
    } @else {
      <div class="view-main"><div class="desk mid"><div class="question"><h2 [style]="'margin: 0'">LibreOffice draws it</h2><p class="mut gap">That takes some seconds.</p><v-meter class="gap" name="Drawing" [part]="0" [all]="1" /><div class="line gap"><button type="button" class="btn" (click)="stop.abort()">Stop</button></div></div></div></div>
    }
  `,
})
export class Office {
  private readonly link = inject(Link);
  readonly v = input.required<Viewed>();
  protected readonly state = signal<Outside | null>(null);
  protected readonly copy = signal('');
  protected readonly problem = signal('');
  protected stop = new AbortController();
  constructor() {
    effect(() => {
      this.v();
      untracked(() => void this.begin());
    });
  }
  protected async begin(): Promise<void> {
    const v = this.v();
    if (v.inside) return this.problem.set('LibreOffice gets only files that lie on the disk. Take this one out, or open it in another program.');
    try {
      const s = await v.program('office');
      this.state.set(s);
      v.other.set({ ...s, of: 'office' });
      if (!s.on) return v.status.set(`${s.name} is not switched on`);
      this.stop = new AbortController();
      const began = Date.now();
      const c = await this.link.outside<{ copy: string }>('office', 'look', { at: v.place, stop: this.stop.signal });
      v.ends.push(() => void this.link.outside('office', 'close', { copy: c.copy }).catch(() => undefined));
      v.other.update((o) => o && { ...o, took: Date.now() - began });
      this.copy.set(c.copy);
    } catch (e) {
      this.problem.set(e instanceof VcolError && e.quiet ? 'It was stopped.' : messageOf(e));
    }
  }
}
@Component({
  selector: 'v-office-side',
  imports: [Kv],
  template: `
    @if (v().other(); as o) {
      <section class="part"><v-kv [of]="[['Shown as', 'PDF, a private copy'], ['Drawn by', o.name], ['Version', o.version ?? '-'], ['Took', o.took ? sec(o.took) : '-']]" /></section>
    }
    <section class="part"><h3>It can look a little different</h3><p class="small">If a font is not on this computer, another one takes its place, and lines break elsewhere.</p></section>
    <section class="part"><h3>What is not shown</h3><p class="small">Movement, sound in slides and the notes of the speaker.</p></section>
    <section class="part"><h3>To change it</h3><p class="small">"Open in .." takes it to a program of yours and brings the new one back. "Save as .." makes a .docx of a text, which Vcol can change itself; what Word files cannot hold is lost then.</p></section>
  `,
})
export class OfficeSide {
  readonly v = input.required<Viewed>();
  protected readonly sec = (ms: number): string => plural(Math.max(1, Math.round(ms / 1000)), 'second');
}

const ENDS: Readonly<Record<string, readonly [string, string]>> = {
  pdf: ['to send and to print', 'every program shows it the same'], odp: ['slides, open format', 'can be changed again'], pptx: ['slides', 'can be changed again'], ppt: ['slides, for very old programs', 'loses the most'],
  docx: ['a text, as Vcol can change it', 'can be changed again'], odt: ['a text, open format', 'can be changed again'], rtf: ['a text, for old programs', 'loses some looks'], txt: ['only the words', 'loses all looks'],
  html: ['a page for a browser', ''], svg: ['the first page as a drawing', 'only one'], png: ['the first page as a picture', 'only one'], jpg: ['the first page as a picture', 'only one'],
};
/** A document as another kind, by LibreOffice. */
@Component({
  selector: 'v-save-as',
  host: { class: 'sheet' },
  template: `
    <div class="body">
      <div class="head"><h1>Save {{ v().name }} as ..</h1><span class="mut">the old file stays</span></div>
      <h2>Which kind</h2>
      <table class="plain" [style]="'margin-top: 10px'">
        <thead><tr><th>Ending</th><th>What it is</th><th></th></tr></thead>
        <tbody>
          @for (k of kinds.value() ?? []; track k) {
            <tr [style.background]="k === to() ? 'var(--cho)' : null" [style]="'cursor: pointer'" (click)="to.set(k)"><td><label class="tick" [style]="'min-height: 0'"><input type="radio" name="kind" [checked]="k === to()" (change)="to.set(k)" /><span>.{{ k }}</span></label></td><td>{{ ends[k]?.[0] }}</td><td class="mut">{{ ends[k]?.[1] }}</td></tr>
          }
        </tbody>
      </table>
      <h2 [style]="'margin-top: 28px'">Where to</h2>
      <div class="line"><span class="mono cut" [style]="'flex: 1'">{{ target() }}</span><button type="button" class="btn" (click)="where()">Another place ..</button></div>
      <label class="tick gap"><input type="checkbox" [checked]="replace()" (change)="replace.set(!replace())" /><span>put it in the place of a file that is there already</span></label>
      <div class="note"><b>What gets lost</b><span>Movement and sound are not in a PDF. Fonts that are missing here are replaced by others.</span></div>
    </div>
    <div class="foot"><span class="said">It takes some seconds, and can be stopped</span><button type="button" class="btn" (click)="v().saveAs.set(false)">Cancel</button><button type="button" class="btn main" (click)="save()">Save</button></div>
  `,
})
export class SaveAs {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly ends = ENDS;
  protected readonly to = signal('pdf');
  protected readonly replace = signal(false);
  protected readonly place = signal<{ readonly folder: number; readonly path: string } | null>(null);
  protected readonly kinds = resource({
    loader: async () => {
      const k = await this.link.outside<Readonly<Record<string, { read: readonly string[]; write: readonly string[] }>>>('office', 'can');
      const own = ending(this.v().name);
      const mine = Object.values(k).find((g) => g.read.includes(own))?.write ?? ['pdf'];
      return Object.keys(ENDS).filter((e) => mine.includes(e) && e !== own);
    },
  });
  protected readonly target = computed(() => {
    const p = this.place();
    const v = this.v();
    return (p ?? { path: under(aboveOf(v.place.path), v.name.replace(/\.[^.]*$/, '')) }).path.replace(/\.(pdf|odp|pptx?|docx|odt|rtf|txt|html|svg|png|jpg)$/, '') + '.' + this.to();
  });
  protected async where(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'Where to', want: 'new', first: nameOf(this.target()), button: 'Take this' });
    if (p) this.place.set(p);
  }
  protected async save(): Promise<void> {
    const v = this.v();
    const to = { folder: this.place()?.folder ?? v.place.folder, path: this.target() };
    v.saveAs.set(false);
    await this.shell.try(() => this.shell.job(v.keeper.app, `Save ${nameOf(to.path)}`, (stop, on) => this.link.convert('office', v.place, to, { to: this.to(), replace: this.replace() }, { stop, on: (p) => on(p.done, p.total) })));
    this.shell.say(`${nameOf(to.path)} is there`);
  }
}

interface Copy {
  readonly id: string;
  readonly name: string;
  readonly from: string;
  readonly app?: string;
  readonly edit: boolean;
  readonly changed: boolean;
  readonly busy: boolean;
  readonly since: number | string;
  readonly saved?: number | string;
}
/** With a program of this computer: a copy goes there, and comes back when the person says so. */
@Component({
  selector: 'v-open-in',
  imports: [Icon, Seg],
  host: { class: 'sheet' },
  template: `
    <div class="body">
      <div class="head"><h1>Open {{ v().name }} in ..</h1><span class="mut">with a program on this computer</span></div>
      @if (problem()) {
        <div class="note plain"><b>{{ problem() }}</b><span>On a server the programs are those of the computer where Vcol runs, so this is missing in the browser. Take the file out instead.</span></div>
      } @else {
        <div class="rows">
          @for (a of apps(); track a.id) {
            <button type="button" class="row bold" [class.now]="a.id === app()" (click)="app.set(a.id)"><v-icon name="out2" /><span class="key">{{ a.name }}</span><span class="val">{{ a.usual ? 'the one this computer usually takes' : '' }}</span></button>
          } @empty {
            <div class="row"><span class="mut">Looking for programs ..</span></div>
          }
        </div>
        <h2 [style]="'margin: 28px 0 10px'">What do you want to do</h2>
        <v-seg name="What for" [of]="[[false, 'Only look'], [true, 'Change it']]" [width]="110" [(value)]="edit" />
        <label class="line gap"><span class="mut" [style]="'width: 128px'">Name of the copy</span><input #n class="field" [style]="'width: 300px'" [value]="v().name" (input)="name.set(n.value)" /></label>
        <div class="note plain"><b>Vcol makes a copy for the program</b><span>The file in {{ v().keeper.holds }} is not touched until you bring the changed copy back.</span></div>
      }
      @if (copies().length) {
        <h2 [style]="'margin: 28px 0 10px'">Open in other programs</h2>
        <table class="plain">
          <thead><tr><th>File</th><th>State</th><th></th></tr></thead>
          <tbody>
            @for (c of copies(); track c.id) {
              <tr>
                <td>{{ c.name }}</td>
                <td>{{ c.changed ? 'changed and saved' : c.busy ? 'still open, not changed' : 'not changed' }}</td>
                <td [style]="'text-align: right; white-space: nowrap'">
                  <button type="button" class="btn" [class.main]="c.changed" [disabled]="!c.changed" (click)="back(c)">Bring it back</button>
                  <button type="button" class="btn" (click)="drop(c)">Drop the copy ..</button>
                </td>
              </tr>
            }
          </tbody>
        </table>
      }
    </div>
    <div class="foot"><span class="said">Programs and scripts are never opened this way</span><button type="button" class="btn" (click)="v().openIn.set(false)">Back to the file</button><button type="button" class="btn main" [disabled]="!app()" (click)="open()">Open</button></div>
  `,
})
export class OpenIn {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly apps = signal<readonly { readonly id: string; readonly name: string; readonly usual?: boolean }[]>([]);
  protected readonly app = signal('');
  protected readonly edit = signal(false);
  protected readonly name = signal('');
  protected readonly problem = signal('');
  protected readonly copies = signal<readonly Copy[]>([]);
  constructor() {
    effect((clean) => {
      const v = this.v();
      untracked(() => {
        this.edit.set(v.keeper.why() === null);
        this.link.link<{ apps: readonly { id: string; name: string; usual?: boolean }[] }>('apps', { name: v.name }).then((r) => {
          this.apps.set(r.apps);
          this.app.set((r.apps.find((a) => a.usual) ?? r.apps[0])?.id ?? '');
        }, (e: unknown) => this.problem.set(messageOf(e)));
        void this.look();
      });
      const t = setInterval(() => void this.look(), 3000);
      clean(() => clearInterval(t));
    });
  }
  private async look(): Promise<void> {
    this.copies.set(await this.link.link<readonly Copy[]>('list').catch(() => []));
  }
  protected async open(): Promise<void> {
    const v = this.v();
    await this.shell.try(() => this.link.link('open', { at: v.place, inside: v.inside || undefined, app: this.app(), name: this.name().trim() || undefined, edit: this.edit() }));
    v.status.set(this.edit() ? `${v.name} is open in another program` : `A copy of ${v.name} is open in another program`);
    await this.look();
  }
  protected async back(c: Copy): Promise<void> {
    try {
      await this.link.link('take', { copy: c.id });
    } catch (e) {
      if (!(e instanceof VcolError) || e.code !== CODE.CONFLICT) return this.shell.fail(e);
      const k = await ask(this.shell, `Bring ${c.name} back?`, ['Somebody changed the file here while you worked on the copy.', 'Bringing it back now would replace the work of the others.'], [['Leave both as they are', true], ['Bring it back anyway']]);
      if (k !== 1 || !(await this.shell.try(() => this.link.link('take', { copy: c.id, force: true })))) return;
    }
    this.shell.say(`${c.name} is back in ${this.v().keeper.holds}`);
    this.v().keeper.saved?.(this.v());
    await this.look();
  }
  protected async drop(c: Copy): Promise<void> {
    if (c.changed && (await ask(this.shell, `Drop the copy of ${c.name}?`, ['It has changes that were not brought back. They are gone then.'], [['Keep it', true], ['Drop it']])) !== 1) return;
    await this.shell.try(() => this.link.link('close', { copy: c.id, force: true }));
    await this.look();
  }
}
@Component({
  selector: 'v-open-in-side',
  template: `
    <section class="part"><h3>1. A copy</h3><p class="small">goes into a private folder of your account.</p></section>
    <section class="part"><h3>2. You work in the program</h3><p class="small">and save there as always.</p></section>
    <section class="part"><h3>3. Vcol sees that it was saved</h3><p class="small">and asks if it may come back. Nothing is lost if the computer stops in between.</p></section>
    <section class="part"><h3>Not brought back by itself</h3><p class="small">Only you decide which state is the right one.</p></section>
  `,
})
export class OpenInSide {}

interface Can {
  readonly video: readonly { readonly name: string; readonly about: string }[];
  readonly audio: readonly { readonly name: string; readonly about: string }[];
}
const CASES = ['webm', 'mkv', 'mp4', 'mov', 'gif', 'opus', 'flac', 'mp3', 'm4a', 'wav', 'png', 'jpg', 'webp', 'avif'] as const;
/** A film or a sound as another kind, or a part of it, by ffmpeg. */
@Component({
  selector: 'v-media-as',
  imports: [Pick],
  host: { class: 'sheet' },
  template: `
    <div class="body">
      <div class="head"><h1>Save {{ v().name }} as ..</h1><span class="mut">the old file stays</span></div>
      @if (v().kind() !== 'picture') {
        <h2>Which part</h2>
        <div class="line gap">
          <span class="mut">From</span><input #a class="field" [style]="'width: 96px'" aria-label="From" [value]="from()" (change)="from.set(a.value)" />
          <span class="mut">to</span><input #b class="field" [style]="'width: 96px'" aria-label="To" placeholder="its end" [value]="end()" (change)="end.set(b.value)" />
          <span class="small">as 3:26 or 1:02:03.5</span><span [style]="'flex: 1'"></span><button type="button" class="btn" (click)="from.set('0:00'); end.set('')">All of it</button>
        </div>
      }
      <h2 [style]="'margin-top: 28px'">How</h2>
      <div class="two gap" [style]="'gap: 10px 40px'">
        <label class="line"><span class="mut" [style]="'width: 100px'">Kind</span><v-pick name="Kind" [of]="cases()" [(value)]="to" /></label>
        @if (v().kind() !== 'picture') {
          <label class="line"><span class="mut" [style]="'width: 100px'">Quality</span><input #q class="field" [style]="'width: 200px'" inputmode="numeric" placeholder="as ffmpeg likes, 0 to 63" [value]="quality()" (change)="quality.set(q.value)" /></label>
          <label class="line"><span class="mut" [style]="'width: 100px'">Picture</span><v-pick name="Picture" [of]="videos()" [(value)]="video" /></label>
          <label class="line"><span class="mut" [style]="'width: 100px'">Pictures</span><input #p class="field" [style]="'width: 200px'" inputmode="numeric" placeholder="as it is, or so many a second" [value]="fps()" (change)="fps.set(p.value)" /></label>
          <label class="line"><span class="mut" [style]="'width: 100px'">Sound</span><v-pick name="Sound" [of]="audios()" [(value)]="audio" /></label>
          <label class="line"><span class="mut" [style]="'width: 100px'">Channels</span><v-pick name="Channels" [of]="[[0, 'as it is'], [1, '1'], [2, '2']]" [(value)]="channels" /></label>
        }
        <label class="line"><span class="mut" [style]="'width: 100px'">Width</span><input #w class="field" [style]="'width: 200px'" inputmode="numeric" placeholder="as it is" [value]="width()" (change)="width.set(w.value)" /></label>
      </div>
      <div class="gap">
        @if (v().kind() === 'film') {
          <label class="tick"><input type="checkbox" [checked]="silent()" (change)="silent.set(!silent())" /><span>without sound</span></label>
        }
        <label class="tick"><input type="checkbox" [checked]="bare()" (change)="bare.set(!bare())" /><span>without title, place and other notes</span></label>
        <label class="tick"><input type="checkbox" [checked]="replace()" (change)="replace.set(!replace())" /><span>put it in the place of a file that is there already</span></label>
      </div>
      @if (v().kind() !== 'picture') {
        <div class="note plain"><b>"The same bytes" is much faster</b><span>If kind and size stay, picture and sound can be copied as they are. Then a cut falls on the nearest whole picture.</span></div>
      }
    </div>
    <div class="foot"><span class="said">It runs as a job and can be stopped</span><button type="button" class="btn" (click)="v().saveAs.set(false)">Cancel</button><button type="button" class="btn main" (click)="save()">Save ..</button></div>
  `,
})
export class MediaAs {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly from = signal('0:00');
  protected readonly end = signal('');
  protected readonly to = signal('webm');
  protected readonly video = signal('');
  protected readonly audio = signal('');
  protected readonly quality = signal('');
  protected readonly fps = signal('');
  protected readonly width = signal('');
  protected readonly channels = signal(0);
  protected readonly silent = signal(false);
  protected readonly bare = signal(true);
  protected readonly replace = signal(false);
  protected readonly can = resource({ loader: () => this.link.outside<Can>('ffmpeg', 'can') });
  protected readonly cases = computed(() => CASES.filter((_, k) => (this.v().kind() === 'film' ? k < 10 : this.v().kind() === 'sound' ? k > 4 && k < 10 : k > 9)).map((c) => [c, `.${c}`] as const));
  protected readonly videos = computed(() => this.names(this.can.hasValue() ? this.can.value().video : []));
  protected readonly audios = computed(() => this.names(this.can.hasValue() ? this.can.value().audio : []));
  private names(all: Can['video']): readonly (readonly [string, string])[] {
    return [['', 'as ffmpeg likes'], ['copy', 'the same bytes'], ...all.map((c) => [c.name, c.about || c.name] as const)];
  }
  constructor() {
    effect(() => {
      const k = this.v().kind();
      untracked(() => this.to.set(k === 'sound' ? 'opus' : k === 'picture' ? 'png' : 'webm'));
    });
  }
  private ms(s: string): number | undefined {
    if (!s.trim()) return undefined;
    const n = s.trim().split(':').reduce((a, x) => 60 * a + Number(x), 0);
    return Number.isFinite(n) && n >= 0 ? Math.round(1000 * n) : NaN;
  }
  protected async save(): Promise<void> {
    const v = this.v();
    const a = this.ms(this.from()) ?? 0;
    const b = this.ms(this.end());
    if (Number.isNaN(a) || Number.isNaN(b) || (b !== undefined && b <= a)) return this.shell.say('The times do not fit: the end has to be behind the beginning');
    const place = await chooseFile(this.shell, { title: 'Save as', want: 'new', first: `${v.name.replace(/\.[^.]*$/, '')}.${this.to()}`, button: 'Save here' });
    if (!place) return;
    const n = (s: string): number | undefined => (s.trim() && Number.isFinite(Number(s)) ? Number(s) : undefined);
    const q = { to: this.to(), replace: this.replace(), ...(a ? { from_ms: a } : {}), ...(b === undefined ? {} : { length_ms: b - a }), video: this.video() || undefined, audio: this.audio() || undefined, quality: n(this.quality()), fps: n(this.fps()), width: n(this.width()), channels: this.channels() || undefined, silent: this.silent() || undefined, no_tags: this.bare() || undefined };
    v.saveAs.set(false);
    await this.shell.try(() => this.shell.job(v.keeper.app, `Save ${nameOf(place.path)}`, (stop, on) => this.link.convert('ffmpeg', v.place, place, q, { stop, on: (p) => on(p.done, p.total) })));
  }
}
@Component({
  selector: 'v-media-as-side',
  template: `
    <section class="part"><h3>Kinds of files</h3><p class="small">Film: mp4, mkv, webm, mov, gif. Sound: mp3, m4a, flac, wav, opus. Picture: png, jpg, webp, avif.</p></section>
    <section class="part"><h3>Patents</h3><p class="small">H.264, H.265 and AAC can need a licence when you pass a film on. VP9, AV1, Opus and FLAC are meant to be free of that.</p></section>
    <section class="part"><h3>Only what this one can</h3><p class="small">The lists are asked from the ffmpeg on this computer. Another one can know others.</p></section>
  `,
})
export class MediaAsSide {}

/** Settings: the programs of others. */
@Component({
  selector: 'v-programs',
  host: { class: 'sheet' },
  template: `
    <div class="body">
      <div class="head"><h1>Programs of others</h1><span class="mut">Vcol comes with none of them and fetches none</span></div>
      @for (s of all(); track s.name) {
        <div class="box pad" [style]="'margin-bottom: 16px'">
          <div class="line"><h2 [style]="'margin: 0'">{{ s.name }}</h2><span class="half" [class]="s.on ? 'grn' : 'mut'">{{ s.on ? 'on' : 'off' }}</span><span class="mut" [style]="'flex: 1; text-align: right'">{{ s.site }}</span></div>
          <p class="mut gap">{{ $index ? 'Pictures, sound and film that the browser cannot show, the drawing of a sound, cutting and saving as other kinds.' : 'Slides and older documents: shows them, and saves them as other kinds. Some seconds for each file.' }}</p>
          <div class="line gap"><span class="mut" [style]="'width: 88px'">Where it is</span><span [style]="'flex: 1'">{{ s.found ? 'found on this computer' : 'not found. In an unusual place: vcol external link ' + ($index ? 'ffmpeg' : 'libreoffice') + ' PATH' }}</span></div>
          <div class="line"><span class="mut" [style]="'width: 88px'">Version</span><span class="half" [style]="'flex: 1'">{{ s.version ?? 'not known, it was not started yet' }}</span><button type="button" class="btn" [class.main]="!s.on" [disabled]="!s.found && !s.on" (click)="turn($index, s)">{{ s.on ? 'Switch off' : 'Switch on ..' }}</button></div>
        </div>
      }
      <h2>What holds for all of them</h2>
      <p class="mut lines" [style]="'line-height: 22px'">Off until you say yes, for your account only. No file can switch them on. One file at a time, with a limit of time, and always to be stopped.
They run with the rights of your account: this is no locked box. Files of Vcol are never given to them. Copies for looking at go when a file is closed, at the latest after a week.</p>
    </div>
  `,
})
export class Programs {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  protected readonly all = signal<readonly Outside[]>([]);
  constructor() {
    void this.look();
  }
  private async look(): Promise<void> {
    this.all.set((await this.shell.try(() => this.link.outside<readonly Outside[]>('office', 'state'))) ?? []);
  }
  protected async turn(k: number, s: Outside): Promise<void> {
    const p: Maker = k ? 'ffmpeg' : 'office';
    if (!s.on && (await ask(this.shell, `Switch ${s.name} on?`, TELLS[p].risks, [['Not now'], ['Switch it on', true]])) !== 1) return;
    await this.shell.try(() => this.link.outside(p, s.on ? 'off' : 'on'));
    await this.look();
  }
}
