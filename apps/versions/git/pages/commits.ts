import { Component, computed, effect, input, resource, signal } from '@angular/core';
import { moment, plural, sum } from '../../../../packages/common/data';
import { Icon } from '../../../../packages/common/ui/icon';
import { iconOf } from '../../../../packages/common/ui/icon-of';
import { Choice, Kv, Pick, Tick } from '../../../../packages/common/ui/parts';
import { Diff } from '../diff';
import { Answered, Changed, Commit, FileDiff, lanes, patchOf, short } from '../model';
import { GitPage, GitSide, both } from './base';

const H = 52;
const COLOURS = ['var(--s1)', 'var(--s4)', 'var(--s3)', 'var(--s2)'];
export const SIGN = { new: 'plus', changed: 'edit', gone: 'cross', moved: 'move', copied: 'copy' } as const;
export const added = (f: { readonly add: number | null; readonly del: number | null }): string => (f.add === null ? 'no text' : [f.add ? `+${f.add}` : '', f.del ? `-${f.del}` : ''].filter(Boolean).join(' '));
export const lines = (f: FileDiff): string => [f.add ? `${plural(f.add, 'line')} new` : '', f.del ? `${f.del} gone` : ''].filter(Boolean).join(', ');

/** All commits of all branches, with the lines between them. */
@Component({
  selector: 'g-commits',
  imports: [Pick, Icon],
  template: `
    <div class="body">
      <div class="head"><h1>Commits</h1><span class="mut">newest first</span><span class="end" [style]="'margin-left: auto'"><v-pick name="Branches" [of]="branches()" [(value)]="branch" /><v-pick name="By" [of]="people()" [(value)]="who" /><input #f class="field" [style]="'width: 130px'" placeholder="all files" aria-label="File" [value]="file()" (change)="file.set(f.value.trim())" /></span></div>
      <div class="log" role="listbox" aria-label="Commits" [style.--lanes.px]="wide()">
        <div class="log-head"><span class="mono">Commit</span><span class="what">What was done</span><span class="by">By</span><span class="when">When</span></div>
        <svg [attr.width]="wide()" [attr.height]="shown().length * 52" aria-hidden="true">
          @for (p of paths(); track $index) {
            <path [attr.d]="p[0]" fill="none" [attr.stroke]="p[1]" stroke-width="2" />
          }
          @for (l of lane(); track $index) {
            <circle [attr.cx]="x(l.at)" [attr.cy]="$index * 52 + 26" r="5" [attr.stroke]="colour(l.at)" stroke-width="2" [attr.fill]="shown()[$index]!.id === here() ? 'var(--surf)' : colour(l.at)" />
          }
        </svg>
        @for (k of shown(); track k.id) {
          <button type="button" class="log-row" role="option" [attr.aria-selected]="u().picked() === k" (click)="u().picked.set(k)" (dblclick)="u().commit(k.id)" (keydown.enter)="u().commit(k.id)"><span class="mono">{{ short(k.id) }}</span><span class="what"><b class="cut">{{ k.title }}</b>@for (n of c().namesAt(k.id); track n) {<span class="chip"><v-icon [name]="isTag(n) ? 'label' : 'branch'" />{{ n }}</span>}</span><span class="by mut cut">{{ k.name }}</span><span class="when mut">{{ moment(k.ms) }}</span></button>
        }
      </div>
      @if (some.isLoading()) {
        <p class="wait">Looking ..</p>
      }
      <p class="small gap">A ring is where the branch of the work folder stands.{{ c().more() ? ' Only the last 500 of each branch are shown.' : '' }}</p>
    </div>
    @if (u().picked(); as k) {
      <div class="foot"><span class="said">1 commit chosen</span><button type="button" class="btn" (click)="u().takeBack(k.id)">Take it back ..</button><button type="button" class="btn" (click)="u().compare(c().branch(), k.id)">Compare ..</button><button type="button" class="btn main" (click)="u().commit(k.id)">Look at it</button></div>
    }
  `,
})
export class Commits extends GitPage {
  protected readonly short = short;
  protected readonly moment = moment;
  protected readonly branch = signal('');
  protected readonly who = signal('');
  protected readonly file = signal('');
  protected readonly branches = computed(() => [['', 'all branches'] as const, ...(this.c().info()?.branches ?? []).map((b) => [b.name, b.name] as const)]);
  protected readonly people = computed(() => [['', 'everybody'] as const, ...[...new Set(this.c().commits().map((k) => k.name))].sort().map((n) => [n, n] as const)]);
  protected readonly some = resource({ params: () => (this.branch() || this.file() ? { b: this.branch() || this.c().main(), f: this.file(), i: this.c().info() } : undefined), loader: ({ params: p }) => this.c().ask<readonly Commit[]>({ do: 'log', at: p.b, ...(p.f ? { path: p.f } : {}), most: 500 }) });
  protected readonly shown = computed(() => {
    const all = this.branch() || this.file() ? (this.some.hasValue() ? this.some.value() : []) : this.c().commits();
    return this.who() ? all.filter((k) => k.name === this.who()) : all;
  });
  protected readonly lane = computed(() => lanes(this.shown()));
  protected readonly wide = computed(() => 44 + 24 * Math.min(8, Math.max(0, ...this.lane().map((l) => l.at))));
  protected readonly here = computed(() => this.c().now()?.shows ?? '');
  protected readonly x = (l: number): number => 22 + Math.min(8, l) * 24;
  protected readonly colour = (l: number): string => COLOURS[l % COLOURS.length]!;
  protected readonly paths = computed(() =>
    this.lane().flatMap((l, k) =>
      l.to.map(([row, at, look]) => {
        const [p, q, y1, y2] = [this.x(l.at), this.x(at), k * H + H / 2, row * H + H / 2];
        return [p === q ? `M${p},${y1}L${q},${y2}` : p < q ? `M${p},${y1}L${q},${y1 + H * 0.6}L${q},${y2}` : `M${p},${y1}L${p},${y2 - H * 0.6}L${q},${y2}`, this.colour(look)] as const;
      }),
    ),
  );
  constructor() {
    super();
    effect(() => this.u().status.set(`${plural(this.shown().length, 'commit')}, ${plural(this.c().info()?.branches.length ?? 0, 'branch', 'branches')}`));
  }
  protected isTag(n: string): boolean {
    return !!this.c().info()?.tags.some((t) => t.name === n);
  }
}
@Component({
  selector: 'g-commit-side',
  imports: [Kv, Icon],
  template: `
    @if (u().picked(); as k) {
      <section class="part"><h2 [style]="'margin-bottom: 8px'">{{ k.title }}</h2><v-kv [of]="facts()" /><p class="lines">{{ k.text }}</p></section>
      @if (c().namesAt(k.id).length) {
        <section class="part"><h3>In</h3>@for (n of c().namesAt(k.id); track n) {<span class="chip"><v-icon name="branch" />{{ n }}</span>}</section>
      }
      <section class="part"><button type="button" class="link" (click)="u().newBranch(k.id)">New branch from here ..</button><button type="button" class="link" (click)="tag(k)">Give it a tag ..</button><button type="button" class="link" (click)="u().files_(k.id)">Files of this state</button></section>
    }
  `,
})
export class CommitSide extends GitSide {
  private readonly show = resource({ params: () => this.u().picked()?.id, loader: ({ params: commit }) => this.c().ask<{ files: readonly Changed[] }>({ do: 'show', commit }) });
  protected readonly facts = computed(() => {
    const k = this.u().picked()!;
    const f = this.show.hasValue() ? this.show.value()?.files : undefined;
    return [['By', k.name], ['When', moment(k.ms)], ['Stands on', k.parents.map(short).join(', ') || 'nothing'], ['Changed', f ? `${plural(f.length, 'file')}, +${sum(f.map((x) => x.add ?? 0))} -${sum(f.map((x) => x.del ?? 0))}` : '..']] as const;
  });
  protected async tag(k: Commit): Promise<void> {
    const { askText } = await import('../../../../packages/common/ui/ask');
    const name = await askText(this.shell, { title: `A tag for ${short(k.id)}`, value: '', button: 'Give the tag' });
    if (name) await this.u().does({ do: 'tag', name, at: k.id }, `${name} is at ${short(k.id)}`);
  }
}

@Component({
  selector: 'g-one-commit',
  imports: [Diff],
  template: `
    <div class="body">
      <div class="head" [style]="'margin-bottom: 4px'"><h1>{{ k()?.title ?? short(id()) }}</h1></div>
      <p class="mut lines" [style]="'margin-bottom: 18px'">{{ k()?.text }}</p>
      @if (patch.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      }
      @for (f of files(); track f.path) {
        <div class="block" [attr.data-path]="f.path"><div class="line" [style]="'margin-bottom: 8px'"><b>{{ f.path }}</b><span class="small">{{ lines(f) }}</span></div><g-diff [of]="f" [bare]="bare()" /></div>
      } @empty {
        <p class="wait">{{ patch.isLoading() ? 'Reading ..' : 'Nothing is different.' }}</p>
      }
      @if (patch.value()?.more) {
        <p class="small">Only the first 4 MB are shown.</p>
      }
    </div>
    <div class="foot"><span class="said">{{ k()?.parents?.length ? 'Compared with the commit before it, ' + short(k()!.parents[0]!) : 'It is the first commit' }}</span><button type="button" class="btn" (click)="u().takeBack(id())">Take it back ..</button><button type="button" class="btn main" (click)="u().files_(id())">Files of this state</button></div>
  `,
})
export class OneCommit extends GitPage {
  readonly id = input.required<string>();
  protected readonly short = short;
  protected readonly lines = lines;
  private readonly mine = this.shell.now()!;
  protected readonly bare = both(this.mine, 'bare', () => signal(false));
  private readonly list = both(this.mine, 'files', () => signal<readonly FileDiff[]>([]));
  protected readonly k = computed(() => this.c().commit(this.id()));
  protected readonly patch = resource({ params: () => this.id(), loader: ({ params: to }) => this.c().ask<{ patch: string; more: boolean }>({ do: 'diff', to }) });
  protected readonly files = computed(() => patchOf(this.patch.hasValue() ? this.patch.value().patch : ''));
  constructor() {
    super();
    effect(() => {
      this.list.set(this.files());
      this.u().status.set(`Commit ${short(this.id())}: ${plural(this.files().length, 'file')}`);
    });
  }
}
/** Files of a difference in the right pane: a click goes to one. */
export function goTo(path: string): void {
  document.querySelector(`.page-in:not([hidden]) [data-path="${CSS.escape(path)}"]`)?.scrollIntoView({ block: 'start' });
}
@Component({
  selector: 'g-one-commit-side',
  imports: [Kv, Icon, Tick],
  template: `
    @if (k(); as x) {
      <section class="part"><v-kv [of]="[['By', x.name], ['When', moment(x.ms)], ['Stands on', stands()], ['Branch', c().namesAt(x.id).join(', ') || '-']]" /></section>
    }
    <section class="part"><h3>Files</h3>
      @for (f of files(); track f.path) {
        <button type="button" class="line" [style]="'width: 100%; min-height: 28px; margin: 0'" (click)="goTo(f.path)"><v-icon [name]="icon(f.path)" /><span class="cut" [style]="'flex: 1'">{{ f.path }}</span><span class="mono mut" [style]="'font-size: 12px'">{{ added(f) }}</span></button>
      }
    </section>
    <section class="part"><h3>Shown</h3><v-tick [value]="true" [off]="true">only what is different</v-tick><v-tick [value]="bare()" (valueChange)="bare.set($event)">without changed blanks</v-tick></section>
  `,
})
export class OneCommitSide extends GitSide {
  protected readonly moment = moment;
  protected readonly added = added;
  protected readonly icon = iconOf;
  protected readonly goTo = goTo;
  protected get bare() {
    return both(this.page(), 'bare', () => signal(false));
  }
  protected readonly files = computed(() => both(this.page(), 'files', () => signal<readonly FileDiff[]>([]))());
  protected readonly k = computed(() => this.c().commit(String(this.page().inputs['id'])));
  protected readonly stands = computed(() => this.k()?.parents.map(short).join(', ') || 'nothing');
}

interface BackOf {
  readonly title: ReturnType<typeof signal<string>>;
  readonly why: ReturnType<typeof signal<string>>;
  readonly onNew: ReturnType<typeof signal<boolean>>;
}
const backOf = (p: Parameters<typeof both>[0], first = ''): BackOf => both(p, 'back', () => ({ title: signal(first), why: signal(''), onNew: signal(true) }));
/** A new commit that undoes what an old one did. */
@Component({
  selector: 'g-back',
  imports: [Diff],
  template: `
    <div class="body">
      <div class="head" [style]="'margin-bottom: 8px'"><h1>Take back {{ short(id()) }}</h1><span class="mut">{{ k()?.title }}, {{ k()?.name }}, {{ moment(k()?.ms ?? 0) }}</span></div>
      <p class="mut" [style]="'margin-bottom: 18px'">A new commit undoes what that one did. The old one stays in the history, with all that came after it.</p>
      @for (f of files(); track f.path) {
        <div class="block"><div class="line" [style]="'margin-bottom: 8px'"><b>{{ f.path }}</b><span class="small">{{ lines(f) }}</span></div><g-diff [of]="f" /></div>
      } @empty {
        <p class="wait">{{ patch.isLoading() ? 'Reading ..' : 'Nothing to take back.' }}</p>
      }
    </div>
    <div class="foot"><span class="said">{{ plural(files().length, 'file') }}</span><button type="button" class="btn" (click)="shut()">Cancel</button><button type="button" class="btn main" [disabled]="busy() || !files().length" (click)="go()">Take it back</button></div>
  `,
})
export class TakeBack extends GitPage {
  readonly id = input.required<string>();
  protected readonly short = short;
  protected readonly moment = moment;
  protected readonly plural = plural;
  protected readonly lines = lines;
  protected readonly busy = signal(false);
  private readonly mine = this.shell.now()!;
  protected readonly k = computed(() => this.c().commit(this.id()));
  /** The other way round: from the commit to the one before it. */
  protected readonly patch = resource({ params: () => ({ id: this.id(), before: this.k()?.parents[0] }), loader: ({ params: p }) => (p.before ? this.c().ask<{ patch: string }>({ do: 'diff', from: p.id, to: p.before }) : Promise.resolve({ patch: '' })) });
  protected readonly files = computed(() => patchOf(this.patch.hasValue() ? this.patch.value().patch : ''));
  constructor() {
    super();
    effect(() => {
      const b = backOf(this.mine);
      if (!b.title()) b.title.set(`Take back: ${this.k()?.title ?? short(this.id())}`);
      this.u().status.set('Nothing is written yet');
    });
  }
  protected async go(): Promise<void> {
    const b = backOf(this.mine);
    const c = this.c();
    this.busy.set(true);
    let into = c.main();
    const r = await this.shell.try(async () => {
      if (b.onNew()) {
        into = `back-${short(this.id())}`;
        if (!c.tip(into)) await c.ask({ do: 'branch', name: into, at: c.main() });
      }
      return c.ask<Answered>({ do: 'back', commit: this.id(), into, text: `${b.title()}${b.why() ? `\n\n${b.why()}` : ''}`, by: { name: this.u().user() } });
    });
    this.busy.set(false);
    if (!(await this.u().done(r, `Taken back on ${into}`, { from: `the taking back of ${short(this.id())}`, into, again: (solved) => c.ask<Answered>({ do: 'back', commit: this.id(), into, text: b.title(), solved, by: { name: this.u().user() } }) }))) return;
    this.shut();
    if (b.onNew()) this.u().propose(into);
  }
}
@Component({
  selector: 'g-back-side',
  imports: [Choice],
  template: `
    <section class="part"><h3>What it is called</h3><input #t class="field" aria-label="Title" [value]="b().title()" (input)="b().title.set(t.value)" /><h3 [style]="'margin-top: 8px'">Why</h3><textarea #w class="field" rows="4" aria-label="Why" [value]="b().why()" (input)="b().why.set(w.value)"></textarea></section>
    <section class="part"><h3>Where</h3><v-choice name="Where" [of]="ways()" [value]="b().onNew()" (valueChange)="turn($event)" /></section>
  `,
})
export class TakeBackSide extends GitSide {
  protected readonly b = computed(() => backOf(this.page()));
  protected readonly ways = computed(() => [[true, 'on a new branch, then propose it', ''], [false, `on ${this.c().main()}`, this.c().guarded(this.c().main()) ? `only by a proposal, ${this.c().main()} has a rule` : '']] as const);
  protected turn(v: boolean): void {
    if (v || !this.c().guarded(this.c().main())) this.b().onNew.set(v);
  }
}
