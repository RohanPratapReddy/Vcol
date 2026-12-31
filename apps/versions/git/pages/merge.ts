import { Component, computed, effect, input, linkedSignal, resource, signal } from '@angular/core';
import { plural } from '../../../../packages/common/data';
import { Icon } from '../../../../packages/common/ui/icon';
import { Source } from '../../../../packages/common/view/source';
import { words } from '../diff';
import { Answered, Changed, Conflict, Solved } from '../model';
import { GitPage, GitSide, both } from './base';

/** A text with the marks of both sides, taken apart. Between two conflicts stands what fits. */
interface Spot {
  readonly before: string;
  readonly ours: string;
  readonly theirs: string;
  readonly base: string | null;
}
interface Apart {
  readonly spots: readonly Spot[];
  readonly end: string;
}
export function apart(text: string): Apart {
  const spots: Spot[] = [];
  let part: 'before' | 'ours' | 'base' | 'theirs' = 'before';
  let now: Record<'before' | 'ours' | 'base' | 'theirs', string[]> = { before: [], ours: [], base: [], theirs: [] };
  let has = false;
  for (const l of text.split('\n')) {
    if (part === 'before' && l.startsWith('<<<<<<< ')) part = 'ours';
    else if (part === 'ours' && l.startsWith('||||||| ')) (part = 'base'), (has = true);
    else if ((part === 'ours' || part === 'base') && l === '=======') part = 'theirs';
    else if (part === 'theirs' && l.startsWith('>>>>>>> ')) {
      spots.push({ before: now.before.join('\n'), ours: now.ours.join('\n'), theirs: now.theirs.join('\n'), base: has ? now.base.join('\n') : null });
      now = { before: [], ours: [], base: [], theirs: [] };
      part = 'before';
      has = false;
    } else now[part].push(l);
  }
  return { spots, end: now.before.join('\n') };
}
type How = 'ours' | 'theirs' | 'both' | 'own';
interface Answer {
  readonly how: How;
  readonly text: string;
}
interface State {
  readonly conflicts: ReturnType<typeof signal<readonly Conflict[]>>;
  readonly answers: ReturnType<typeof signal<ReadonlyMap<string, Answer>>>;
  readonly at: ReturnType<typeof signal<string>>;
  readonly text: ReturnType<typeof signal<string>>;
  readonly files: ReturnType<typeof signal<readonly Changed[]>>;
}
const stateOf = (p: Parameters<typeof both>[0]): State => both(p, 'merge', () => ({ conflicts: signal<readonly Conflict[]>([]), answers: signal<ReadonlyMap<string, Answer>>(new Map()), at: signal(''), text: signal(''), files: signal<readonly Changed[]>([]) }));
const key = (path: string, n: number): string => `${n}:${path}`;
/** How many places of a file have an answer, and how many there are. */
function told(s: State, c: Conflict): readonly [number, number] {
  const n = c.text === null ? 1 : apart(c.text).spots.length;
  return [Array.from({ length: n }, (_, k) => s.answers().has(key(c.path, k))).filter(Boolean).length, n];
}

/** One branch comes into another. Whatever both have changed is asked, place by place, and nothing is written before. */
@Component({
  selector: 'g-merge',
  imports: [Icon, Source],
  template: `
    <div class="body">
      <div class="head"><h1>Merge {{ from() }} into {{ into() }}</h1><span class="mut">nothing is changed until you press Merge</span></div>
      @if (file(); as f) {
        <div class="line" [style]="'margin-bottom: 12px'"><b>{{ f.path }}</b><span class="small amb">{{ f.text === null ? 'Only one side can stay' : 'Both have changed the same lines, place ' + (n() + 1) + ' of ' + spots().length }}</span>
          @if (spots().length > 1) {
            <button type="button" class="link" [disabled]="!n()" (click)="n.set(n() - 1)">Place before</button><button type="button" class="link" [disabled]="n() >= spots().length - 1" (click)="n.set(n() + 1)">Next place</button>
          }
        </div>
        @if (spot(); as x) {
          @if (x.base !== null) {
            <div class="box pad" [style]="'margin-bottom: 10px'"><b>Before</b>&ngsp;<span class="mut">where both began</span><pre class="mono gap" [style]="'white-space: pre-wrap'">@for (l of x.base.split(nl); track $index) {<span>@for (w of words(l); track $index) {<span [class]="w.look">{{ w.t }}</span>}{{ nl }}</span>}</pre></div>
          }
          <div class="two" [style]="'gap: 10px'">
            @for (s of sides(); track s[0]) {
              <div class="box pad" [style.border-color]="answer()?.how === s[0] ? 'var(--blu)' : null"><b>{{ s[1] }}</b><pre class="mono gap" [style]="'white-space: pre-wrap'">@for (l of s[2].split(nl); track $index) {<span>@for (w of words(l); track $index) {<span [class]="w.look">{{ w.t }}</span>}{{ nl }}</span>}</pre></div>
            }
          </div>
        }
        <h3 [style]="'margin: 20px 0 8px'">Take</h3>
        <div class="line">
          <button type="button" class="btn" [class.main]="answer()?.how === 'ours'" (click)="take('ours')">{{ into() }}</button><button type="button" class="btn" [class.main]="answer()?.how === 'theirs'" (click)="take('theirs')">{{ from() }}</button>
          @if (spot()) {
            <button type="button" class="btn" [class.main]="answer()?.how === 'both'" (click)="take('both')">both, one after the other</button><button type="button" class="btn" [class.main]="answer()?.how === 'own'" (click)="take('own')"><v-icon name="edit" /> write it myself</button>
          }
        </div>
        @if (spot() && answer(); as a) {
          <h3 [style]="'margin: 20px 0 8px'">What comes out</h3>
          <div [style]="'display: flex; height: 160px'"><v-source [style]="'flex: 1'" name="What comes out" [text]="a.text" [first]="1" [writes]="a.how === 'own'" (edited)="own($event.now)" /></div>
          <p class="small gap">{{ a.how === 'own' ? 'Written by you. ' : '' }}The lines above and below it fit together by themselves.</p>
        }
      } @else {
        <p>{{ plural(s.files().length, 'file') }} of {{ from() }} {{ s.files().length === 1 ? 'comes' : 'come' }} into {{ into() }}.</p>
        <p class="mut gap">When you press Merge, everything that fits together is put together. If both have changed the same lines, you are asked here first, and nothing is written.</p>
      }
    </div>
    <div class="foot"><span class="said">{{ foot() }}</span><button type="button" class="btn" (click)="shut()">Give up</button><button type="button" class="btn main" [disabled]="busy() || open() > 0" (click)="go()">Merge</button></div>
  `,
})
export class Merge extends GitPage {
  readonly from = input.required<string>();
  readonly into = input.required<string>();
  readonly talk = input(0);
  /** Conflicts that another page has found already. */
  readonly first = input<readonly Conflict[]>([]);
  readonly again = input<((s: readonly Solved[]) => Promise<Answered>) | null>(null);
  protected readonly nl = '\n';
  protected readonly plural = plural;
  protected readonly words = words;
  protected readonly busy = signal(false);
  protected readonly s = stateOf(this.shell.now()!);
  protected readonly file = computed(() => this.s.conflicts().find((f) => f.path === this.s.at()) ?? this.s.conflicts()[0] ?? null);
  private readonly parts = computed(() => (this.file()?.text ? apart(this.file()!.text!) : null));
  protected readonly spots = computed(() => this.parts()?.spots ?? []);
  protected readonly n = linkedSignal({ source: this.file, computation: () => 0 });
  protected readonly spot = computed(() => this.spots()[this.n()] ?? null);
  protected readonly sides = computed(() => [['ours', this.into(), this.spot()!.ours], ['theirs', this.from(), this.spot()!.theirs]] as const);
  protected readonly answer = computed(() => (this.file() ? this.s.answers().get(key(this.file()!.path, this.n())) : undefined));
  private readonly all = computed(() => this.s.conflicts().reduce((a, c) => a + told(this.s, c)[1], 0));
  protected readonly open = computed(() => this.all() - this.s.conflicts().reduce((a, c) => a + told(this.s, c)[0], 0));
  protected readonly foot = computed(() => (this.all() ? `${plural(this.all(), 'conflict')}, ${plural(this.all() - this.open(), 'answer')}` : ''));
  private readonly diff = resource({ params: () => (this.again() ? undefined : { from: this.into(), to: this.from() }), loader: ({ params: p }) => this.c().ask<{ files: readonly Changed[] }>({ do: 'diff', ...p }) });
  constructor() {
    super();
    effect(() => {
      if (this.first().length && !this.s.conflicts().length) this.s.conflicts.set(this.first());
    });
    effect(() => {
      if (this.diff.hasValue()) this.s.files.set(this.diff.value().files);
      if (!this.s.text()) this.s.text.set(`Merge ${this.from()}`);
    });
    effect(() => this.u().status.set(this.all() ? `${plural(this.all(), 'conflict')}, ${this.open() ? `${this.open()} open` : 'answered'}` : `${this.from()} into ${this.into()}`));
  }
  protected take(how: How): void {
    const x = this.spot();
    const text = !x ? '' : how === 'ours' ? x.ours : how === 'theirs' ? x.theirs : how === 'both' ? [x.ours, x.theirs].filter(Boolean).join('\n') : (this.answer()?.text ?? x.ours);
    this.set({ how, text });
  }
  protected own(text: string): void {
    this.set({ how: 'own', text });
  }
  private set(a: Answer): void {
    this.s.answers.update((m) => new Map(m).set(key(this.file()!.path, this.n()), a));
  }
  private solved(): readonly Solved[] {
    return this.s.conflicts().map((c) => {
      const a = (k: number): Answer => this.s.answers().get(key(c.path, k))!;
      if (c.text === null) return { path: c.path, take: a(0).how as 'ours' | 'theirs' };
      const p = apart(c.text);
      const out: string[] = [];
      // an empty text between two places is no line of its own
      p.spots.forEach((x, k) => {
        if (x.before || (k > 0 && this.kept(c.text!, k))) out.push(x.before);
        if (a(k).text) out.push(a(k).text);
      });
      out.push(p.end);
      return { path: c.path, text: out.join('\n') };
    });
  }
  /** Whether an empty line stands between place k and the one before it. */
  private kept(text: string, k: number): boolean {
    let n = 0;
    const l = text.split('\n');
    for (let i = 0; i < l.length; i++) if (l[i]!.startsWith('>>>>>>> ') && ++n === k) return !l[i + 1]?.startsWith('<<<<<<< ');
    return false;
  }
  protected async go(): Promise<void> {
    const c = this.c();
    this.busy.set(true);
    const solved = this.s.conflicts().length ? { solved: this.solved() } : {};
    const by = { name: this.u().user() };
    const r = await this.shell.try(() => (this.again() ? this.again()!(solved.solved ?? []) : this.talk() ? c.ask<Answered>({ do: 'agree', number: this.talk(), text: this.s.text(), by, ...solved }) : c.ask<Answered>({ do: 'merge', from: this.from(), into: this.into(), text: this.s.text(), by, ...solved })));
    this.busy.set(false);
    if (!r) return;
    if (r.conflicts?.length) {
      // somebody has changed the branch meanwhile: answers to places that are the same still count
      const was = new Map(this.s.conflicts().map((x) => [x.path, x.text]));
      this.s.answers.update((m) => new Map([...m].filter(([k]) => r.conflicts!.some((x) => k.endsWith(`:${x.path}`) && was.get(x.path) === x.text))));
      this.s.conflicts.set(r.conflicts);
      return;
    }
    await this.u().again();
    this.shut();
    this.u().status.set(r.nothing ? 'Nothing was different' : `${this.from()} is in ${this.into()}`);
    if (this.talk()) this.u().talk(this.talk());
    else this.u().branches(c.tip(this.into()) ? this.into() : c.main());
  }
}
@Component({
  selector: 'g-merge-side',
  imports: [Icon],
  template: `
    <section class="part"><h3>Files</h3>
      @for (f of s().conflicts(); track f.path) {
        <button type="button" class="line" [style]="'width: 100%; min-height: 28px; margin: 0'" (click)="s().at.set(f.path)"><v-icon [name]="done(f) ? 'tick' : 'warn'" [class]="done(f) ? 'grn' : 'amb'" /><span class="cut" [style]="'flex: 1'">{{ f.path }}</span><span class="mut">{{ done(f) ? 'answered' : 'open' }}</span></button>
      }
      @for (f of rest(); track f.path) {
        <div class="line" [style]="'min-height: 28px; margin: 0'"><v-icon name="tick" class="grn" /><span class="cut" [style]="'flex: 1'">{{ f.path }}</span><span class="mut">{{ f.what }}</span></div>
      }
    </section>
    <section class="part"><h3>Text of the commit</h3><input #t class="field" aria-label="Text of the commit" [value]="s().text()" (input)="s().text.set(t.value)" /></section>
    @if (guard(); as n) {
      <section class="part"><h3>{{ into() }} has a rule</h3><p class="small">{{ n }} other {{ n === 1 ? 'person has' : 'people have' }} to say yes. {{ talk() ? 'You are merging proposal ' + talk() + '.' : 'It goes in only by a proposal.' }}</p></section>
    }
  `,
})
export class MergeSide extends GitSide {
  protected readonly s = computed(() => stateOf(this.page()));
  protected readonly into = computed(() => String(this.page().inputs['into']));
  protected readonly talk = computed(() => Number(this.page().inputs['talk'] ?? 0));
  protected readonly guard = computed(() => this.c().guarded(this.into()));
  protected readonly rest = computed(() => this.s().files().filter((f) => !this.s().conflicts().some((c) => c.path === f.path)));
  protected done(f: Conflict): boolean {
    const [a, b] = told(this.s(), f);
    return a === b;
  }
}
