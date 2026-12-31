import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { copyText, moment } from '../data';
import { Shell } from '../frame/shell';
import { Page, Use } from '../frame/use';
import { ask } from '../ui/ask';
import { chooseFile } from '../ui/files';
import { Kv, Pick, Seg, Tick } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { Link, Place, aboveOf, nameOf, under } from '../wire/link';

/** What a seal says of itself (vcol_seal, backend/porting/tools/connect/connect.h). */
interface Info {
  readonly sealed?: boolean;
  readonly proven?: boolean;
  readonly level?: number;
  readonly number?: number;
  readonly time_ms?: number;
  readonly who?: string;
  /** Fingerprints of keys, or "password". */
  readonly by?: readonly string[];
  /** What was written there: file, note, to. */
  readonly attributes?: Readonly<Record<string, string>>;
}
type What = 'seal' | 'sign' | 'keys';
const LEVELS = [[1, 'Everybody may read it'], [2, 'Names, types and places are hidden'], [3, 'All of it is encrypted, in a new file']] as const;
const LEVEL: Readonly<Record<number, string>> = { 1: 'readable by all', 2: 'names and types hidden', 3: 'all of it encrypted' };

/**
 * A seal or a signature on a file, and pairs of keys. A password lives in its field until it was used, and goes nowhere else; the service never
 * shows a secret key, so its file is named here and not chosen.
 */
@Component({
  selector: 'v-protect',
  imports: [Kv, Pick, Seg, Tick],
  template: `
    <div class="body">
      <div class="head"><h1>Seal and sign</h1><span class="mut cut">{{ name() }}</span></div>
      <v-seg name="What to do" [of]="ways" [width]="110" [(value)]="what" />

      @if (what() === 'seal') {
        <section class="block gap"><h2>{{ sealed() ? 'It is sealed' : 'It has no seal' }}</h2>
          @if (info.isLoading()) {
            <p class="mut">Looking ..</p>
          } @else if (why()) {
            <p class="amb" role="alert">{{ why() }}</p>
          } @else if (sealed()) {
            <v-kv [of]="facts()" />
            <p class="small">This is what the file says of itself. Only a check with the key or the password proves it.</p>
          } @else {
            <p class="small">A seal finds every change, also one by somebody who computes all checksums again.</p>
          }
          @if (proof(); as p) {
            <div class="note plain gap" role="status"><b>The seal is right.</b><span>{{ p }}</span></div>
          }
        </section>
        <section class="block gap"><h2>With what</h2>
          <v-seg name="With what" [of]="withs" [width]="130" [(value)]="by" />
          @if (by() === 'key') {
            <label class="line gap"><span class="mut" [style]="'width: 130px'">File of the key</span><input #k class="field mono" [style]="'flex: 1; max-width: 420px'" autocomplete="off" spellcheck="false" [placeholder]="sealed() ? 'keys/me.pub' : 'keys/me.key'" [value]="key()" (input)="key.set(k.value)" /><button type="button" class="btn" (click)="pub(key)">A .pub ..</button></label>
          }
          <label class="line gap"><span class="mut" [style]="'width: 130px'">{{ by() === 'key' ? 'Its password' : 'Password' }}</span><input #w type="password" class="field" [style]="'flex: 1; max-width: 420px'" autocomplete="off" [placeholder]="by() === 'key' ? 'only when it has one' : ''" [value]="word()" (input)="word.set(w.value)" /></label>
          @if (!sealed()) {
            @if (by() === 'word') {
              <label class="line gap"><span class="mut" [style]="'width: 130px'">Once more</span><input #g type="password" class="field" [style]="'flex: 1; max-width: 420px'" autocomplete="off" [value]="again()" (input)="again.set(g.value)" /></label>
              @if (again() && again() !== word()) {
                <p class="amb small">These are two different passwords</p>
              }
              <p class="small gap">Whoever can check it with the password can also seal it. With a pair of keys only you can seal.</p>
            }
            <div class="line gap"><span class="mut" [style]="'width: 130px'">What stays seen</span><v-pick name="What stays seen" [of]="levels" [(value)]="level" /></div>
            <label class="line gap"><span class="mut" [style]="'width: 130px'">Note</span><input #n class="field" [style]="'flex: 1; max-width: 420px'" [value]="note()" (input)="note.set(n.value)" /></label>
          }
        </section>
      } @else if (what() === 'sign') {
        <section class="block gap"><h2>A signature in a file of its own</h2>
          <p class="small">The file itself stays as it is. Any change to it makes the signature wrong.</p>
          <label class="line gap"><span class="mut" [style]="'width: 130px'">File of the key</span><input #k class="field mono" [style]="'flex: 1; max-width: 420px'" autocomplete="off" spellcheck="false" placeholder="NAME.key to sign, NAME.pub to check" [value]="key()" (input)="key.set(k.value)" /><button type="button" class="btn" (click)="pub(key)">A .pub ..</button></label>
          <label class="line gap"><span class="mut" [style]="'width: 130px'">Its password</span><input #w type="password" class="field" [style]="'flex: 1; max-width: 420px'" autocomplete="off" placeholder="only when it has one" [value]="word()" (input)="word.set(w.value)" /></label>
          <label class="line gap"><span class="mut" [style]="'width: 130px'">Signature</span><input #s class="field mono" [style]="'flex: 1; max-width: 420px'" autocomplete="off" spellcheck="false" [value]="signature()" (input)="own.set(s.value)" /></label>
          @if (proof(); as p) {
            <div class="note plain gap" role="status"><b>The signature is right.</b><span>{{ p }}</span></div>
          }
        </section>
      } @else {
        <section class="block gap"><h2>A new pair of keys</h2>
          <p class="small">The secret part, NAME.key, seals and signs: keep it to yourself. The public part, NAME.pub, checks: give it to everybody who should.</p>
          <div class="gap"><v-seg name="What for" [of]="kinds" [width]="130" [(value)]="kind" /></div>
          <label class="line gap"><span class="mut" [style]="'width: 130px'">Name</span><input #k class="field mono" [style]="'flex: 1; max-width: 420px'" autocomplete="off" spellcheck="false" placeholder="keys/me" [value]="pair()" (input)="pair.set(k.value)" /></label>
          <label class="line gap"><span class="mut" [style]="'width: 130px'">Password</span><input #w type="password" class="field" [style]="'flex: 1; max-width: 420px'" autocomplete="new-password" [value]="word()" (input)="word.set(w.value)" /></label>
          <label class="line gap"><span class="mut" [style]="'width: 130px'">Once more</span><input #g type="password" class="field" [style]="'flex: 1; max-width: 420px'" autocomplete="new-password" [value]="again()" (input)="again.set(g.value)" /></label>
          @if (again() !== word()) {
            <p class="amb small">These are two different passwords</p>
          } @else if (!word()) {
            <p class="small">Without a password everybody who gets the file NAME.key can use it. A lost password cannot be found again.</p>
          }
          @if (kind() === 'seal') {
            <div class="gap"><v-tick [(value)]="strong" note="Larger seals, and a little slower">Stronger keys</v-tick></div>
          }
          @if (made(); as m) {
            <div class="note plain gap" role="status"><b>{{ m.name }}.key and {{ m.name }}.pub are there.</b><span class="mono">{{ m.fingerprint }}</span></div>
          }
        </section>
      }
    </div>
    <div class="foot"><span class="said" role="status">{{ busy() ? 'Working ..' : '' }}</span>
      @if (busy(); as b) {
        <button type="button" class="btn" (click)="b.abort()">Stop</button>
      } @else if (what() === 'seal') {
        @if (sealed()) {
          <button type="button" class="btn" [disabled]="!ready()" (click)="open()">Take the seal off ..</button>
          <button type="button" class="btn main" [disabled]="!ready()" (click)="check()">Check it</button>
        } @else {
          <button type="button" class="btn main" [disabled]="!ready() || !!why() || (by() === 'word' && again() !== word())" (click)="seal()">Seal it ..</button>
        }
      } @else if (what() === 'sign') {
        <button type="button" class="btn" [disabled]="!key().trim() || !signature().trim()" (click)="checkSign()">Check it</button>
        <button type="button" class="btn main" [disabled]="!key().trim().endsWith('.key') || !signature().trim()" (click)="sign()">Sign it</button>
      } @else {
        @if (made(); as m) {
          <button type="button" class="btn" (click)="copy(m.fingerprint)">Copy the fingerprint</button>
        }
        <button type="button" class="btn main" [disabled]="!pair().trim() || again() !== word()" (click)="make()">Make them</button>
      }
    </div>
  `,
})
export class Protect {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<Use>();
  readonly at = input.required<Place>();
  protected readonly ways = [['seal', 'Seal'], ['sign', 'Signature'], ['keys', 'New keys']] as const;
  protected readonly withs = [['key', 'A key'], ['word', 'A password']] as const;
  protected readonly kinds = [['seal', 'For seals'], ['sign', 'For signatures']] as const;
  protected readonly levels = LEVELS;
  protected readonly what = signal<What>('seal');
  protected readonly by = signal<'key' | 'word'>('key');
  protected readonly kind = signal<'seal' | 'sign'>('seal');
  protected readonly key = signal('');
  protected readonly word = signal('');
  protected readonly again = signal('');
  protected readonly note = signal('');
  protected readonly pair = signal('');
  protected readonly strong = signal(false);
  protected readonly level = signal<1 | 2 | 3>(1);
  protected readonly own = signal<string | null>(null);
  protected readonly made = signal<{ readonly name: string; readonly fingerprint: string } | null>(null);
  protected readonly proof = signal('');
  protected readonly busy = signal<AbortController | null>(null);
  protected readonly name = computed(() => nameOf(this.at().path));
  /** Beside the file, unless another name was written. */
  protected readonly signature = computed(() => this.own() ?? `${this.at().path}.sig`);
  protected readonly info = resource({ params: () => this.at(), loader: ({ params, abortSignal }) => this.link.use<Info>('seal', params, { do: 'info' }, { stop: abortSignal }) });
  private readonly now = computed(() => (this.info.hasValue() ? this.info.value() : null));
  protected readonly why = computed(() => (this.info.error() ? messageOf(this.info.error()) : ''));
  protected readonly sealed = computed(() => !!this.now()?.sealed);
  protected readonly facts = computed<readonly (readonly [string, string, string?])[]>(() => {
    const i = this.now();
    if (!i) return [];
    return [['Sealed', moment(i.time_ms ?? 0)], ['It is seal number', String(i.number ?? '')], ['What stays seen', LEVEL[i.level ?? 0] ?? ''], ['By', (i.by ?? []).map((b) => (b === 'password' ? 'a password' : b)).join(', '), 'mono'], ...(i.attributes?.['note'] ? [['Note', i.attributes['note']] as const] : [])];
  });
  protected readonly ready = computed(() => (this.by() === 'key' ? !!this.key().trim() : !!this.word()));

  constructor() {
    effect(() => {
      this.what();
      this.forget();
      this.proof.set('');
    });
    // what was proven holds for this file only
    effect(() => {
      this.at();
      this.proof.set('');
      this.made.set(null);
    });
  }
  private forget(): void {
    this.word.set('');
    this.again.set('');
  }
  private place(path: string): Place {
    return { folder: this.at().folder, path: path.trim() };
  }
  private with(): object {
    if (this.by() === 'word' && this.what() === 'seal') return { password: this.word() };
    return { ...this.place(this.key()), ...(this.word() ? { password: this.word() } : {}) };
  }
  /** The password goes out of its field as soon as it was sent. */
  private async does<R>(f: (stop: AbortSignal) => Promise<R>): Promise<R | undefined> {
    const stop = new AbortController();
    this.busy.set(stop);
    this.proof.set('');
    const p = this.shell.try(() => f(stop.signal));
    this.forget();
    try {
      return await p;
    } finally {
      this.busy.set(null);
    }
  }
  protected async pub(into: { set(v: string): void }): Promise<void> {
    const f = await chooseFile(this.shell, { title: 'Which public key?', end: '.pub', button: 'Take it', start: { folder: this.at().folder, path: aboveOf(this.at().path) } });
    if (!f) return;
    if (f.folder !== this.at().folder) this.shell.say('The key has to be in the same place as the file');
    else into.set(f.path);
  }
  protected async seal(): Promise<void> {
    const level = this.level();
    const lines = level === 3 ? ['A new file is written, and the one that is open stays as it is, readable by all.'] : ['It cannot be changed any more until its seal is taken off, which needs the same key or password.', 'Vcol cannot open it when the key or the password is lost.'];
    let to: Place | undefined;
    if (level === 3) {
      to = await chooseFile(this.shell, { title: 'The encrypted file', want: 'new', first: this.name().replace(/\.vcol$/, ''), end: '.vcolx', button: 'Take this' });
      if (!to) return;
    } else if ((await ask(this.shell, `Seal ${this.name()}?`, lines, [['Leave it'], ['Seal it', true]])) !== 1) return;
    const key = this.with();
    const r = await this.does((stop) => this.link.use<Info>('seal', this.at(), { do: 'seal', key, level, ...(this.note().trim() ? { note: this.note().trim() } : {}) }, { stop, ...(to ? { to } : {}) }));
    if (!r) return;
    this.shell.say(to ? `${nameOf(to.path)} is there` : `${this.name()} is sealed`);
    this.info.reload();
  }
  protected async check(): Promise<void> {
    const key = this.with();
    const r = await this.does((stop) => this.link.use<Info>('seal', this.at(), { do: 'check', key }, { stop }));
    if (r) this.proof.set(`${r.who && r.who !== 'password' ? `Sealed by ${r.who}` : 'Sealed with this password'}${r.time_ms ? `, ${moment(r.time_ms)}` : ''}. No byte was changed since.`);
  }
  protected async open(): Promise<void> {
    if ((await ask(this.shell, `Take the seal off ${this.name()}?`, ['Afterwards the file can be changed, and nobody can prove any more what was in it when it was sealed.'], [['Leave it'], ['Take it off', true]])) !== 1) return;
    const key = this.with();
    if (!(await this.does((stop) => this.link.use<object>('seal', this.at(), { do: 'unseal', key }, { stop }).then(() => true)))) return;
    this.shell.say(`${this.name()} has no seal any more`);
    this.info.reload();
  }
  protected async sign(): Promise<void> {
    const key = this.with();
    const to = this.place(this.signature());
    if (await this.does((stop) => this.link.use<object>('sign', this.at(), { do: 'sign', key }, { stop, to }).then(() => true))) this.shell.say(`The signature is in ${nameOf(to.path)}`);
  }
  protected async checkSign(): Promise<void> {
    const key = this.with();
    const r = await this.does((stop) => this.link.use<{ fingerprint: string }>('sign', this.at(), { do: 'check', key }, { stop, to: this.place(this.signature()) }));
    if (r) this.proof.set(`By the key ${r.fingerprint}`);
  }
  protected async make(): Promise<void> {
    const name = this.pair().trim().replace(/\.(key|pub)$/, '');
    const o = { do: 'keygen', ...(this.word() ? { password: this.word() } : {}), ...(this.kind() === 'seal' && this.strong() ? { strong: true } : {}) };
    const r = await this.does((stop) => this.link.use<{ fingerprint: string }>(this.kind(), this.place(`${name}.key`), o, { stop, to: this.place(`${name}.pub`) }));
    if (!r) return;
    this.made.set({ name: nameOf(name), fingerprint: r.fingerprint });
    this.key.set(under(aboveOf(name), `${nameOf(name)}.key`));
  }
  protected copy(text: string): void {
    void copyText(text).then(() => this.shell.say('Copied'));
  }
}

export function protect(shell: Shell, u: Use, at: Place): void {
  shell.open(new Page(u, `protect:${at.folder}:${at.path}`, 'Seal and sign', Protect, { u, at }));
}
