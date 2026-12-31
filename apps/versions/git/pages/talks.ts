import { Component, computed, effect, input, linkedSignal, resource, signal } from '@angular/core';
import { moment, plural, sum } from '../../../../packages/common/data';
import { Icon } from '../../../../packages/common/ui/icon';
import { iconOf } from '../../../../packages/common/ui/icon-of';
import { Col, List } from '../../../../packages/common/ui/list';
import { Kv, Pick, Seg, Tick } from '../../../../packages/common/ui/parts';
import { Diff } from '../diff';
import { Changed, Code, FileDiff, Said, Talk, WholeTalk, patchOf, short } from '../model';
import { GitPage, GitSide, both } from './base';
import { onlyIn } from './branches';
import { added, goTo, lines } from './commits';

const picked = signal(0);
const LOOK = { open: ['talk', 'amb'], merged: ['merge', 'pur'], closed: ['cross', 'mut'] } as const;
@Component({
  selector: 'g-talks',
  imports: [List, Seg],
  template: `
    <div class="body">
      <div class="head"><h1>Proposals</h1><span class="mut">a branch that others look at before it is merged</span><span class="end" [style]="'margin-left: auto'"><v-seg name="Which" [of]="[['open', 'Open'], ['merged', 'Merged'], ['', 'All']]" [width]="68" [(value)]="state" /></span></div>
      <v-list [whole]="true" name="Proposals" [height]="46" [rows]="shown()" [cols]="cols" [icon]="icon" [iconLook]="look" [chosen]="chosen()" (chosenChange)="pick($event)" none="There is none." (opened)="u().talk($event.number)" />
      <p class="small gap">A proposal and what is said about it lie beside the code, in the same .vcol.</p>
    </div>
    <div class="foot"><span class="said">{{ one() ? 'Proposal ' + one()!.number + ' is chosen' : '' }}</span><button type="button" class="btn" (click)="u().propose(c().branch())">New proposal ..</button>
      @if (one(); as t) {
        <button type="button" class="btn main" (click)="u().talk(t.number)">Look at it</button>
      }
    </div>
  `,
})
export class Talks extends GitPage {
  protected readonly state = signal<Talk['state'] | ''>('');
  protected readonly shown = computed(() => this.c().talks().filter((t) => !this.state() || t.state === this.state()));
  protected readonly one = computed(() => this.shown().find((t) => t.number === picked()) ?? null);
  protected readonly chosen = computed<ReadonlySet<Talk>>(() => new Set(this.one() ? [this.one()!] : []));
  protected readonly icon = (t: Talk) => LOOK[t.state][0];
  protected readonly look = (t: Talk): string => LOOK[t.state][1];
  protected readonly cols: readonly Col<Talk>[] = [
    { title: 'No.', width: 60, look: 'mono', text: (t) => String(t.number) },
    { title: 'What', grow: 2, text: (t) => t.title },
    { title: 'From, into', text: (t) => `${t.from}, ${t.into}` },
    { title: 'By', width: 90, look: 'mut', text: (t) => t.by },
    { title: 'State', width: 170, text: (t) => (t.state !== 'open' ? t.state : [t.yes ? `${t.yes} yes` : '', t.no ? `${t.no} no` : ''].filter(Boolean).join(', ') || 'waits') },
  ];
  constructor() {
    super();
    effect(() => this.u().status.set(plural(this.c().open().length, 'open proposal')));
  }
  protected pick(s: ReadonlySet<Talk>): void {
    picked.set([...s][0]?.number ?? 0);
  }
}
/** The last word of everybody, as far as it was a yes or a no. */
function votes(said: readonly Said[]): readonly (readonly [string, 'yes' | 'no'])[] {
  const m = new Map<string, 'yes' | 'no'>();
  for (const s of said) if (s.as === 'yes' || s.as === 'no') m.set(s.by, s.as);
  return [...m];
}
@Component({
  selector: 'g-talk-side',
  imports: [Kv, Icon],
  template: `
    @if (all.value(); as t) {
      <section class="part"><h2 [style]="'margin-bottom: 8px'">{{ t.title }}</h2><v-kv [of]="[['By', t.by], ['Since', moment(t.ms)], ['Commits', '' + t.commits.length], ['Words', '' + t.words]]" /></section>
      <section class="part"><h3>Said</h3>
        @for (v of votes(t.said); track v[0]) {
          <div class="line" [style]="'min-height: 28px; margin: 0'"><v-icon name="person" /><span [style]="'flex: 1'">{{ v[0] }}</span><b [class]="v[1] === 'yes' ? 'grn' : 'amb'">{{ v[1] }}</b></div>
        } @empty {
          <p class="small">Nobody has said yes or no yet.</p>
        }
      </section>
    } @else {
      <p class="mut part">Choose a proposal to see it here.</p>
    }
  `,
})
export class TalkSide extends GitSide {
  protected readonly moment = moment;
  protected readonly votes = votes;
  protected readonly all = resource({ params: () => ({ n: picked(), t: this.c().talks() }), loader: ({ params: p }) => (p.n && p.t.some((t) => t.number === p.n) ? this.c().ask<WholeTalk>({ do: 'talk', number: p.n }) : Promise.resolve(null)) });
}

interface TalkState {
  readonly whole: ReturnType<typeof signal<WholeTalk | null>>;
  readonly files: ReturnType<typeof signal<readonly FileDiff[]>>;
  readonly look: ReturnType<typeof signal<'said' | 'changes' | 'commits'>>;
  /** Files that this person has ticked off. Only here, for this window. */
  readonly seen: ReturnType<typeof signal<ReadonlySet<string>>>;
}
const stateOf = (p: Parameters<typeof both>[0]): TalkState => both(p, 'talk', () => ({ whole: signal<WholeTalk | null>(null), files: signal<readonly FileDiff[]>([]), look: signal<'said' | 'changes' | 'commits'>('said'), seen: signal<ReadonlySet<string>>(new Set()) }));
/** What others say about a branch, and what it would change. */
@Component({
  selector: 'g-talk',
  imports: [Seg, Icon, Diff],
  template: `
    @if (all.error(); as e) {
      <p class="amb wait">{{ e.message }}</p>
    } @else if (s.whole(); as t) {
      <div class="body">
        <div class="head"><h1>{{ t.title }}</h1><span class="mut">proposal {{ t.number }}: {{ t.from }} into {{ t.into }}</span><span class="end" [style]="'margin-left: auto'"><v-seg name="What" [of]="looks" [width]="78" [value]="s.look()" (valueChange)="s.look.set($event)" /></span></div>
        @switch (s.look()) {
          @case ('said') {
            @for (w of t.said; track $index) {
              <div class="bubble"><div class="line"><v-icon name="person" /><b>{{ w.by }}</b><span class="mut">{{ moment(w.ms) }}</span>
                @if (w.path) {
                  <button type="button" class="link" (click)="s.look.set('changes')">{{ w.path }}{{ w.line ? ', line ' + w.line : '' }}</button>
                }
                @if (w.as) {
                  <b [class]="w.as === 'yes' || w.as === 'merged' ? 'grn' : 'amb'">{{ { yes: 'said yes', no: 'said no', close: 'closed it', open: 'opened it again', merged: 'merged it' }[w.as] }}</b>
                }
              </div>@if (w.text) {<p>{{ w.text }}</p>}</div>
            }
            @if (t.state === 'open') {
              <label><b>Your words</b><textarea #w class="field gap" [style]="'width: 100%'" rows="4" placeholder="Write what you think .." [value]="text()" (input)="text.set(w.value)"></textarea></label>
            } @else {
              <p class="mut">It is {{ t.state }}.</p>
            }
          }
          @case ('changes') {
            @for (f of s.files(); track f.path) {
              <div class="block" [attr.data-path]="f.path"><div class="line" [style]="'margin-bottom: 8px'"><b>{{ f.path }}</b><span class="small">{{ lines(f) }}</span></div>
                <g-diff [of]="f" [says]="t.state === 'open'" (said)="at.set({ path: f.path, line: $event })" />
                <div [style]="'margin: 10px 0 0 90px; padding-left: 16px; border-left: 2px solid var(--field)'">
                  @for (w of wordsOf(f.path); track $index) {
                    <div class="bubble"><div class="line"><v-icon name="person" /><b>{{ w.by }}</b><span class="mut">{{ moment(w.ms) }}</span><span class="link">line {{ w.line }}</span></div><p>{{ w.text }}</p></div>
                  }
                  @if (at()?.path === f.path) {
                    <div class="bubble" [style]="'border: 2px solid var(--blu)'"><div class="line"><b>To line {{ at()!.line }}</b></div><textarea #l class="field gap" [style]="'width: 100%'" rows="2" aria-label="Your words"></textarea><div class="line gap" [style]="'justify-content: flex-end'"><button type="button" class="btn" (click)="at.set(null)">Cancel</button><button type="button" class="btn main" (click)="say(l.value, '', at()!)">Say it</button></div></div>
                  }
                </div>
              </div>
            } @empty {
              <p class="wait">{{ patch.isLoading() ? 'Reading ..' : 'It changes nothing.' }}</p>
            }
          }
          @case ('commits') {
            @for (k of commits(); track k.id) {
              <button type="button" class="row" (click)="u().commit(k.id)"><span class="mono" [style]="'width: 80px'">{{ short(k.id) }}</span><span class="val cut">{{ k.title }}</span><span class="mut">{{ k.name }}, {{ moment(k.ms) }}</span></button>
            } @empty {
              <p class="mut">All of them are in {{ t.into }}.</p>
            }
          }
        }
      </div>
      <div class="foot"><span class="said">{{ s.look() === 'changes' ? 'Click a number of a line to say something there' : '' }}</span>
        @if (s.look() === 'changes') {
          <button type="button" class="btn" (click)="file(-1)">File before</button><button type="button" class="btn main" (click)="file(1)">Next file</button>
        } @else if (t.state === 'open') {
          <button type="button" class="btn" [disabled]="!text().trim() || busy()" (click)="say(text())">Only say it</button><button type="button" class="btn" [disabled]="busy() || t.by === u().user()" (click)="say(text(), 'no')">No, not like this</button><button type="button" class="btn main" [disabled]="busy() || t.by === u().user()" (click)="say(text(), 'yes')">Yes, it can be merged</button>
        }
      </div>
    } @else {
      <p class="wait">Reading ..</p>
    }
  `,
})
export class OneTalk extends GitPage {
  protected readonly looks = [['said', 'Said'], ['changes', 'Changes'], ['commits', 'Commits']] as const;
  readonly number = input.required<number>();
  readonly look = input<'said' | 'changes'>('said');
  protected readonly s = stateOf(this.shell.now()!);
  protected readonly moment = moment;
  protected readonly short = short;
  protected readonly lines = lines;
  protected readonly text = signal('');
  protected readonly busy = signal(false);
  protected readonly at = signal<{ readonly path: string; readonly line: number } | null>(null);
  private readonly n = signal(0);
  protected readonly all = resource({ params: () => ({ n: this.number(), t: this.c().talks() }), loader: ({ params: p }) => this.c().ask<WholeTalk>({ do: 'talk', number: p.n }) });
  protected readonly commits = computed(() => this.s.whole()?.commits ?? []);
  protected readonly patch = resource({
    params: () => (this.s.whole() ? { from: this.s.whole()!.from, into: this.s.whole()!.into, i: this.c().info(), done: this.s.whole()!.state === 'merged' ? this.s.whole()!.commits : null } : undefined),
    loader: ({ params: p }) => {
      const c = this.c();
      // what a merged one has brought: its branch may be gone or have gone on
      const first = p.done?.at(-1)?.parents[0];
      if (p.done) return first ? c.ask<{ patch: string }>({ do: 'diff', from: first, to: p.done[0]!.id }) : Promise.resolve({ patch: '' });
      const theirs = new Set(onlyIn(c, p.into, '-').map((k) => k.id));
      const base = onlyIn(c, p.from, '-').find((k) => theirs.has(k.id))?.id;
      return c.tip(p.from) ? c.ask<{ patch: string }>({ do: 'diff', from: base ?? p.into, to: p.from }) : Promise.resolve({ patch: '' });
    },
  });
  constructor() {
    super();
    effect(() => this.s.look.set(this.look()));
    effect(() => {
      if (this.all.hasValue()) this.s.whole.set(this.all.value());
      if (this.patch.hasValue()) this.s.files.set(patchOf(this.patch.value().patch));
    });
    effect(() => {
      const t = this.s.whole();
      if (t) this.u().status.set(this.s.look() === 'changes' ? `Proposal ${t.number}: ${plural(this.s.files().length, 'file')}, ${this.s.seen().size} looked at` : t.state !== 'open' ? `Proposal ${t.number} is ${t.state}` : votes(t.said).some((v) => v[0] === this.u().user()) || t.by === this.u().user() ? `Proposal ${t.number}` : `Proposal ${t.number} waits for you`);
    });
  }
  protected wordsOf(path: string): readonly Said[] {
    return this.s.whole()!.said.filter((w) => w.path === path);
  }
  protected file(way: number): void {
    const f = this.s.files();
    this.n.update((k) => Math.max(0, Math.min(f.length - 1, k + way)));
    if (f[this.n()]) goTo(f[this.n()]!.path);
  }
  protected async say(text: string, as: 'yes' | 'no' | '' = '', at?: { readonly path: string; readonly line: number }): Promise<void> {
    if (!text.trim() && !as) return;
    this.busy.set(true);
    const ok = await this.u().does({ do: 'say', number: this.number(), text, ...(as ? { as } : {}), ...(at ? { ...at, commit: this.c().tip(this.s.whole()!.from) } : {}), by: { name: this.u().user() } }, 'It is said');
    this.busy.set(false);
    if (!ok) return;
    this.text.set('');
    this.at.set(null);
    this.all.reload();
  }
}
@Component({
  selector: 'g-talk-one-side',
  imports: [Kv, Icon, Tick],
  template: `
    @if (s().whole(); as t) {
      @if (s().look() === 'changes') {
        <section class="part">
          @for (f of s().files(); track f.path) {
            <button type="button" class="line" [style]="'width: 100%; min-height: 28px; margin: 0'" (click)="goTo(f.path)"><v-icon [name]="icon(f.path)" /><span class="cut" [style]="'flex: 1'">{{ f.path }}</span><span class="mut">{{ said(t, f.path) }}</span></button>
          }
        </section>
        <section class="part"><h3>I have looked at</h3>
          @for (f of s().files(); track f.path) {
            <v-tick [value]="s().seen().has(f.path)" (valueChange)="turn(f.path)">{{ f.path }}</v-tick>
          }
          <p class="small">Only you see these ticks.</p>
        </section>
      } @else {
        <section class="part"><h2 [class]="t.state === 'merged' || (t.may && t.state === 'open') ? 'grn' : 'amb'" [style]="'margin-bottom: 8px'">{{ t.state !== 'open' ? 'It is ' + t.state : t.may ? 'Yes' : 'Not yet' }}</h2>
          @if (t.state === 'open') {
            <div class="line" [style]="'min-height: 28px; margin: 0'"><v-icon [name]="yes() >= wants() ? 'tick' : 'warn'" [class]="yes() >= wants() ? 'grn' : 'amb'" /><span>{{ wants() ? yes() + ' of ' + wants() + (wants() === 1 ? ' other' : ' others') + ' said yes' : yes() ? plural(yes(), 'other') + ' said yes' : 'nobody has to say yes' }}</span></div>
            <div class="line" [style]="'min-height: 28px; margin: 0'"><v-icon [name]="no() ? 'warn' : 'tick'" [class]="no() ? 'amb' : 'grn'" /><span>{{ no() ? no() + ' said no' : 'nobody said no' }}</span></div>
            @if (t.why) {
              <p class="small">{{ t.why }}</p>
            }
            <button type="button" class="btn main gap" [disabled]="!t.may" (click)="u().merge(t.from, t.into, t.number)">Merge ..</button>
          }
        </section>
        <section class="part"><v-kv [of]="[['From', t.from], ['Into', t.into], ['Commits', '' + t.commits.length], ['Files', files()]]" />
          @if (t.state === 'open') {
            <button type="button" class="link" (click)="u().merge(t.into, t.from)">Bring {{ t.into }} into {{ t.from }} ..</button><button type="button" class="link amb" (click)="close(t)">Close without merging ..</button><p class="small">A yes holds for the commits that are there now. New ones ask for a new yes.</p>
          } @else if (t.state === 'closed') {
            <button type="button" class="link" (click)="say(t, 'open')">Open it again</button>
          }
        </section>
      }
    }
  `,
})
export class OneTalkSide extends GitSide {
  protected readonly s = computed(() => stateOf(this.page()));
  protected readonly icon = iconOf;
  protected readonly goTo = goTo;
  protected readonly plural = plural;
  protected readonly wants = computed(() => this.c().guarded(this.s().whole()!.into));
  protected readonly yes = computed(() => votes(this.s().whole()!.said).filter((v) => v[1] === 'yes' && v[0] !== this.s().whole()!.by).length);
  protected readonly no = computed(() => votes(this.s().whole()!.said).filter((v) => v[1] === 'no').length);
  protected readonly files = computed(() => `${this.s().files().length}, +${sum(this.s().files().map((f) => f.add))} -${sum(this.s().files().map((f) => f.del))}`);
  protected said(t: WholeTalk, path: string): string {
    const n = t.said.filter((w) => w.path === path).length;
    return n ? plural(n, 'word') : '';
  }
  protected turn(path: string): void {
    this.s().seen.update((x) => {
      const n = new Set(x);
      if (!n.delete(path)) n.add(path);
      return n;
    });
  }
  protected async say(t: Talk, as: 'close' | 'open'): Promise<void> {
    await this.u().does({ do: 'say', number: t.number, text: '', as, by: { name: this.u().user() } }, as === 'close' ? `Proposal ${t.number} is closed` : `Proposal ${t.number} is open again`);
  }
  protected async close(t: Talk): Promise<void> {
    const { ask } = await import('../../../../packages/common/ui/ask');
    if ((await ask(this.shell, `Close proposal ${t.number}?`, ['It is not merged. The branch stays, and the proposal can be opened again.'], [['Leave it open'], ['Close it', true]])) === 1) await this.say(t, 'close');
  }
}

/** A branch is shown to others before it goes in. */
@Component({
  selector: 'g-new-talk',
  imports: [Pick, List],
  template: `
    <div class="body">
      <div class="head"><h1>New proposal</h1><span class="mut">ask others to look at it before it is merged</span></div>
      <div class="line"><span class="mut">Bring</span><v-pick name="From" [of]="branches()" [(value)]="a" /><span class="mut">into</span><v-pick name="Into" [of]="branches()" [(value)]="b" /></div>
      <h3 [style]="'margin: 24px 0 6px'">What it is</h3><input #t class="field" [style]="'width: 100%'" aria-label="What it is" [value]="title()" (input)="title.set(t.value)" />
      <h3 [style]="'margin: 20px 0 6px'">What others should know</h3><textarea #w class="field" [style]="'width: 100%'" rows="5" aria-label="What others should know" [value]="text()" (input)="text.set(w.value)"></textarea>
      <h2 [style]="'margin: 24px 0 10px'">Comes along <span class="mut">{{ plural(commits().length, 'commit') }}, {{ plural(files().length, 'file') }}</span></h2>
      <v-list [whole]="true" name="Files" [rows]="files()" [cols]="cols" [icon]="icon" [picks]="false" [none]="diff.isLoading() ? 'Comparing ..' : 'Nothing is different.'" />
    </div>
    <div class="foot"><span class="said">Nothing is sent anywhere</span><button type="button" class="btn" (click)="shut()">Cancel</button><button type="button" class="btn main" [disabled]="busy() || !title().trim() || a() === b() || !commits().length" (click)="go()">Propose</button></div>
  `,
})
export class NewTalk extends GitPage {
  readonly from = input.required<string>();
  protected readonly plural = plural;
  protected readonly busy = signal(false);
  protected readonly a = linkedSignal(() => this.from());
  protected readonly b = linkedSignal(() => this.c().main());
  protected readonly branches = computed(() => (this.c().info()?.branches ?? []).map((x) => [x.name, x.name] as const));
  protected readonly commits = computed(() => onlyIn(this.c(), this.a(), this.b()));
  protected readonly title = linkedSignal(() => this.commits()[0]?.title ?? '');
  protected readonly text = linkedSignal(() => this.commits()[0]?.text ?? '');
  protected readonly diff = resource({ params: () => ({ from: this.b(), to: this.a() }), loader: ({ params: p }) => this.c().ask<{ files: readonly Changed[] }>({ do: 'diff', ...p }) });
  protected readonly files = computed(() => (this.diff.hasValue() ? this.diff.value().files : []));
  protected readonly icon = (f: Changed) => iconOf(f.path);
  protected readonly cols: readonly Col<Changed>[] = [{ title: 'File', grow: 2, text: (f) => f.path }, { title: 'What', width: 140, look: 'mut', text: (f) => f.what }, { title: 'Lines', width: 120, right: true, look: 'mono', text: added }];
  constructor() {
    super();
    effect(() => this.u().status.set(`Nothing is sent anywhere, it stays in ${this.u().holds}`));
  }
  protected async go(): Promise<void> {
    this.busy.set(true);
    const r = await this.shell.try(() => this.c().ask<{ number: number }>({ do: 'propose', from: this.a(), into: this.b(), title: this.title(), text: this.text(), by: { name: this.u().user() } }));
    this.busy.set(false);
    if (!r) return;
    await this.u().again();
    this.shut();
    this.u().talk(r.number);
  }
}
@Component({
  selector: 'g-new-talk-side',
  imports: [Icon],
  template: `
    <section class="part"><p>Everybody who may write this code finds it under Proposals.</p></section>
    <section class="part"><h3>{{ n() ? 'For ' + c().main() + ' ' + n() + (n() === 1 ? ' other has' : ' others have') + ' to say yes' : 'Nobody has to say yes for ' + c().main() }}</h3>
      @for (p of people.value() ?? []; track p) {
        <div class="line" [style]="'min-height: 28px; margin: 0'"><v-icon name="person" /><span>{{ p }}</span></div>
      }
      <p class="small">Your own yes does not count.</p>
    </section>
  `,
})
export class NewTalkSide extends GitSide {
  protected readonly n = computed(() => this.c().guarded(this.c().main()));
  protected readonly people = resource({ params: () => this.c().folder, loader: async () => (await whoMay(this.c())).filter((p) => p.may.includes('write') && p.name !== this.u().user()).map((p) => p.name) });
}
/** People and what they may do with the history, by the rights of .vgit. */
export async function whoMay(c: Code): Promise<readonly { readonly name: string; readonly may: readonly string[]; readonly owner: boolean }[]> {
  const path = `${c.folder === '/' ? '' : c.folder}/.vgit`;
  const [facts, stat] = await Promise.all([c.link.use<{ users: readonly { id: number; name: string; kind: string }[] }>('fs', c.place, { do: 'facts' }), c.link.use<{ owner: number }>('fs', c.place, { do: 'stat', path })]);
  const users = facts.users.filter((u) => u.kind === 'user').slice(0, 50);
  const all = await Promise.all(users.map((u) => c.link.use<{ rights: readonly string[] }>('fs', c.place, { do: 'why', path, who: u.name }).then((r) => (r.rights.includes('all') ? ['read', 'write'] : r.rights), () => [])));
  return users.map((u, k) => ({ name: u.name, may: all[k]!, owner: u.id === stat.owner }));
}
