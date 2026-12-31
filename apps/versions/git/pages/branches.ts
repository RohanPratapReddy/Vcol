import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { count, moment, plural, sum } from '../../../../packages/common/data';
import { Shell } from '../../../../packages/common/frame/shell';
import { Icon } from '../../../../packages/common/ui/icon';
import { iconOf } from '../../../../packages/common/ui/icon-of';
import { Col, List } from '../../../../packages/common/ui/list';
import { Choice, Kv, Pick, Tick } from '../../../../packages/common/ui/parts';
import { Win } from '../../../../packages/common/ui/win';
import { Diff } from '../diff';
import type { GitUse } from '../git';
import { Branch, Changed, Code, Commit, FileDiff, patchOf, short } from '../model';
import { GitPage, GitSide, both } from './base';
import { added, goTo, lines } from './commits';

const compared = (b: Branch, main: string): string => (b.name === main ? '' : !b.ahead && !b.behind ? 'the same' : !b.ahead ? `all of it is in ${main}` : [`${b.ahead} more`, b.behind ? `${b.behind} less` : ''].filter(Boolean).join(', '));
@Component({
  selector: 'g-branches',
  imports: [List],
  template: `
    <div class="body">
      <div class="head"><h1>Branches</h1><span class="mut">of {{ c().name }}</span></div>
      <v-list [whole]="true" name="Branches" [height]="44" [rows]="c().info()?.branches ?? []" [cols]="cols()" [icon]="icon" [chosen]="picked()" (chosenChange)="pick($event)" (opened)="u().files_()" (menu)="shell.menu($event.event, u().branchMenu($event.row.name))" />
      <p class="small gap">"2 more, 2 less": 2 commits that {{ c().main() }} does not have, and {{ c().main() }} has 2 that are not here.</p>
    </div>
    <div class="foot"><span class="said">{{ c().branch() }} is chosen</span><button type="button" class="btn" (click)="u().newBranch(c().branch())">New branch ..</button><button type="button" class="btn" [disabled]="main()" (click)="u().compare(c().branch(), c().main())">Compare</button><button type="button" class="btn main" [disabled]="main()" (click)="u().propose(c().branch())">Propose ..</button></div>
  `,
})
export class Branches extends GitPage {
  protected readonly main = computed(() => this.c().branch() === this.c().main());
  protected readonly picked = computed(() => new Set((this.c().info()?.branches ?? []).filter((b) => b.name === this.c().branch())));
  protected readonly icon = (b: Branch) => (b.yes ? ('lock' as const) : ('branch' as const));
  protected readonly cols = computed<readonly Col<Branch>[]>(() => {
    const at = (b: Branch): Commit | undefined => this.c().commit(b.commit);
    return [
      { title: 'Name', grow: 2, text: (b) => b.name },
      { title: 'Commit', width: 110, look: 'mono', text: (b) => short(b.commit) },
      { title: `Compared with ${this.c().main()}`, width: 190, text: (b) => compared(b, this.c().main()) },
      { title: 'Last', width: 150, look: 'mut', text: (b) => moment(at(b)?.ms ?? 0) },
      { title: 'By', width: 110, look: 'mut', text: (b) => at(b)?.name ?? '' },
    ];
  });
  constructor() {
    super();
    effect(() => this.u().status.set(plural(this.c().info()?.branches.length ?? 0, 'branch', 'branches')));
  }
  protected pick(s: ReadonlySet<Branch>): void {
    const b = [...s][0];
    if (b) this.c().branch.set(b.name);
  }
}
@Component({
  selector: 'g-branch-side',
  imports: [Kv],
  template: `
    @if (!main()) {
      <section class="part"><h3>Only here</h3>
        @for (k of only.value() ?? []; track k.id) {
          <button type="button" class="line" [style]="'width: 100%; min-height: 27px; margin: 0'" (click)="u().commit(k.id)"><span class="mono" [style]="'width: 64px; color: var(--blu); font-size: 12px'">{{ short(k.id) }}</span><span class="cut">{{ k.title }}</span></button>
        } @empty {
          <p class="small">Nothing.</p>
        }
      </section>
    }
    <section class="part"><v-kv [of]="facts()" />
      @if (!main()) {
        <button type="button" class="link" (click)="u().merge(c().main(), c().branch())">Bring {{ c().main() }} into it ..</button><button type="button" class="link" (click)="u().does({ do: 'main', name: c().branch() }, c().branch() + ' is the main branch')">Make it the main branch ..</button>
      }
      <button type="button" class="link" (click)="u().renameBranch(c().branch())">Rename ..</button>
      @if (!main()) {
        <button type="button" class="link amb" (click)="u().deleteBranch(c().branch())">Delete the branch ..</button>
      }
    </section>
  `,
})
export class BranchSide extends GitSide {
  protected readonly short = short;
  protected readonly main = computed(() => this.c().branch() === this.c().main());
  protected readonly only = resource({ params: () => ({ b: this.c().branch(), i: this.c().info() }), loader: async ({ params: p }) => onlyIn(this.c(), p.b, this.c().main()) });
  protected readonly facts = computed(() => {
    const d = this.c().info()?.desks.find((x) => x.branch === this.c().branch());
    const t = this.c().open().find((x) => x.from === this.c().branch());
    return [['Work folder', d?.path ?? 'none'], ['Proposal', t ? `${t.number}, open` : 'none']] as const;
  });
}
/** Commits that one branch has and the other has not. */
export function onlyIn(c: Code, from: string, into: string): readonly Commit[] {
  const has = new Set<string>();
  const walk = [c.tip(into) || into];
  while (walk.length) {
    const id = walk.pop()!;
    if (has.has(id)) continue;
    has.add(id);
    walk.push(...(c.commit(id)?.parents ?? []));
  }
  const out = new Map<string, Commit>();
  const next = [c.tip(from) || from];
  while (next.length) {
    const k = c.commit(next.pop()!);
    if (!k || has.has(k.id) || out.has(k.id)) continue;
    out.set(k.id, k);
    next.push(...k.parents);
  }
  return [...out.values()].sort((a, b) => b.ms - a.ms);
}

@Component({
  selector: 'g-new-branch',
  imports: [Win, Pick, Tick],
  template: `
    <v-win title="New branch" [width]="540" (closed)="shell.shut()">
      <h3>Name</h3><input #n class="field" [style]="'width: 100%; margin: 6px 0 18px'" autofocus aria-label="Name" (input)="name.set(n.value.trim())" (keydown.enter)="go()" />
      <h3>Begins at</h3><div [style]="'margin: 6px 0 18px'"><v-pick name="Begins at" [of]="places()" [(value)]="from" /></div>
      <v-tick [(value)]="lay" note="A work folder of its own, so that files of other branches stay where they are.">lay its files into a new work folder</v-tick>
      @if (lay()) {
        <input #d class="field" [style]="'width: 100%'" aria-label="Work folder" [value]="desk()" (input)="desk.set(d.value)" />
      }
      <ng-container foot><button type="button" class="btn" (click)="shell.shut()">Cancel</button><button type="button" class="btn main" [disabled]="!name()" (click)="go()">Make it</button></ng-container>
    </v-win>
  `,
})
export class NewBranch {
  protected readonly shell = inject(Shell);
  readonly u = input.required<GitUse>();
  readonly c = input.required<Code>();
  readonly at = input.required<string>();
  protected readonly name = signal('');
  protected readonly from = linkedSignal(() => this.at());
  protected readonly lay = signal(false);
  protected readonly desk = linkedSignal(() => `${this.c().folder === '/' ? '/work' : this.c().folder}-${this.name()}`);
  protected readonly places = computed(() => {
    const i = this.c().info()!;
    const l = [...i.branches, ...i.tags].map((r) => [r.name, `${r.name}, ${short(r.commit)}`] as const);
    return l.some((x) => x[0] === this.at()) ? l : [[this.at(), short(this.at())] as const, ...l];
  });
  protected async go(): Promise<void> {
    if (!this.name()) return;
    const ok = await this.shell.try(async () => {
      await this.c().ask({ do: 'branch', name: this.name(), at: this.from() });
      if (this.lay()) await this.c().ask({ do: 'desk', path: this.desk(), branch: this.name() });
      return true;
    });
    if (ok) this.shell.shut(this.name());
  }
}
@Component({
  selector: 'g-delete-branch',
  imports: [Win, Kv, Tick],
  template: `
    <v-win [title]="'Delete ' + name() + '?'" [width]="540" (closed)="shell.shut()">
      <p>{{ lonely().length ? 'It has commits that are nowhere else. They go with the next putting together.' : 'Its commits are all in other branches. Only the name goes.' }}</p>
      <div [style]="'margin: 14px 0'"><v-kv [wide]="true" [of]="[['Commit', short(c().tip(name()))], ['Commits that are nowhere else', lonely().length ? count(lonely().length) : 'none'], ['Work folders', desks() || 'none']]" /></div>
      @for (k of lonely().slice(0, 8); track k.id) {
        <p><span class="mono">{{ short(k.id) }}</span> {{ k.title }}</p>
      }
      @if (lonely().length) {
        <div class="gap"><v-tick [(value)]="yes">they may go</v-tick></div>
      }
      <ng-container foot><button type="button" class="btn" (click)="shell.shut()">Keep it</button><button type="button" class="btn main" [disabled]="lonely().length > 0 && !yes()" (click)="go()">Delete the name</button></ng-container>
    </v-win>
  `,
})
export class DeleteBranch {
  protected readonly shell = inject(Shell);
  readonly u = input.required<GitUse>();
  readonly c = input.required<Code>();
  readonly name = input.required<string>();
  protected readonly short = short;
  protected readonly count = count;
  protected readonly yes = signal(false);
  protected readonly lonely = computed(() => {
    const i = this.c().info()!;
    const others = [...i.branches.filter((b) => b.name !== this.name()), ...i.tags].map((r) => new Set(onlyIn(this.c(), this.name(), r.commit).map((k) => k.id)));
    return onlyIn(this.c(), this.name(), '-').filter((k) => others.every((o) => o.has(k.id)));
  });
  protected readonly desks = computed(() => this.c().info()!.desks.filter((d) => d.branch === this.name()).map((d) => d.path).join(', '));
  protected async go(): Promise<void> {
    if (await this.shell.try(() => this.c().ask({ do: 'branch', name: this.name(), drop: true, ...(this.lonely().length ? { anyway: true } : {}) }).then(() => true))) this.shell.shut(true);
  }
}

interface Shown {
  readonly side: ReturnType<typeof signal<boolean>>;
  readonly tables: ReturnType<typeof signal<boolean>>;
  readonly files: ReturnType<typeof signal<readonly FileDiff[]>>;
}
const shownOf = (p: Parameters<typeof both>[0]): Shown => both(p, 'shown', () => ({ side: signal(false), tables: signal(true), files: signal<readonly FileDiff[]>([]) }));
/** A small table in a text file, split at its commas or tabs. */
function cells(line: string): readonly string[] {
  return (line.includes('\t') ? line.split('\t') : [...line.matchAll(/("(?:[^"]|"")*"|[^,]*)(?:,|$)/g)].slice(0, -1).map((m) => m[1]!)).map((s) => s.replace(/^"|"$/g, '').replaceAll('""', '"'));
}
/** What one branch has that another does not have. */
@Component({
  selector: 'g-compare',
  imports: [Pick, Diff],
  template: `
    <div class="body">
      <div class="head"><h1>Compare</h1></div>
      <div class="line" [style]="'margin-bottom: 20px'"><span class="mut">What has</span><v-pick name="Branch" [of]="places()" [(value)]="a" /><span class="mut">that</span><v-pick name="Other" [of]="places()" [(value)]="b" /><span class="mut">does not have</span><button type="button" class="btn" [style]="'margin-left: auto'" (click)="turn()">Turn round</button></div>
      @if (patch.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      }
      @for (f of files(); track f.path) {
        <div class="block" [attr.data-path]="f.path"><div class="line" [style]="'margin-bottom: 8px'"><b>{{ f.path }}</b><span class="small">{{ lines(f) }}</span></div>
          @if (s.tables() && isTable(f)) {
            <div class="box" [style]="'overflow: auto'"><table class="plain"><tbody>
              @for (l of f.lines; track $index) {
                @if (l.sign === '+' || l.sign === '-') {
                  <tr [style.background]="l.sign === '+' ? 'var(--grnbg)' : 'var(--redbg)'"><td [style]="'width: 20px'">{{ l.sign }}</td>@for (x of cells(l.text); track $index) {<td>{{ x }}</td>}</tr>
                }
              }
            </tbody></table></div>
          } @else if (s.side()) {
            <div class="two"><g-diff [of]="half(f, '+')" /><g-diff [of]="half(f, '-')" /></div>
          } @else {
            <g-diff [of]="f" />
          }
        </div>
      } @empty {
        <p class="wait">{{ patch.isLoading() ? 'Comparing ..' : 'Nothing is different.' }}</p>
      }
    </div>
    <div class="foot"><span class="said">{{ foot() }}</span>
      @if (isBranch(a()) && isBranch(b())) {
        <button type="button" class="btn" [disabled]="a() === c().main()" (click)="u().propose(a())">Propose ..</button><button type="button" class="btn main" [disabled]="!files().length" (click)="u().merge(a(), b())">Merge into {{ b() }} ..</button>
      }
    </div>
  `,
})
export class CompareTwo extends GitPage {
  readonly from = input.required<string>();
  readonly into = input.required<string>();
  readonly path = input('');
  protected readonly a = linkedSignal(() => this.from());
  protected readonly b = linkedSignal(() => this.into());
  protected readonly lines = lines;
  protected readonly cells = cells;
  protected readonly s = shownOf(this.shell.now()!);
  protected readonly places = computed(() => {
    const i = this.c().info()!;
    const l = [...i.branches, ...i.tags].map((r) => [r.name, r.name] as const);
    return [...l, ...[this.a(), this.b()].filter((x, k, all) => all.indexOf(x) === k && !l.some((y) => y[0] === x)).map((x) => [x, short(x)] as const)];
  });
  protected readonly patch = resource({
    params: () => ({ a: this.a(), b: this.b(), path: this.path(), i: this.c().info() }),
    loader: async ({ params: p }) => this.c().ask<{ files: readonly Changed[]; patch: string }>({ do: 'diff', from: (await this.base(p.a, p.b)) || p.b, to: p.a, ...(p.path ? { path: p.path } : {}) }),
  });
  /** Where both began: only what `a` did since then counts. */
  private async base(a: string, b: string): Promise<string> {
    const c = this.c();
    if (this.path()) return '';
    const theirs = new Set(onlyIn(c, b, '-').map((k) => k.id));
    return onlyIn(c, a, '-').find((k) => theirs.has(k.id))?.id ?? '';
  }
  protected readonly files = computed(() => patchOf(this.patch.hasValue() ? this.patch.value().patch : ''));
  protected readonly foot = computed(() => `${plural(onlyIn(this.c(), this.a(), this.b()).length, 'commit')}, ${plural(this.files().length, 'file')}, +${sum(this.files().map((f) => f.add))} -${sum(this.files().map((f) => f.del))}`);
  constructor() {
    super();
    effect(() => {
      this.s.files.set(this.files());
      this.u().status.set(`${this.name(this.a())} against ${this.name(this.b())}: ${plural(this.files().length, 'file')}`);
    });
  }
  private name(x: string): string {
    return /^[0-9a-f]{40}$/.test(x) ? short(x) : x;
  }
  protected isBranch(x: string): boolean {
    return !!this.c().tip(x);
  }
  protected isTable(f: FileDiff): boolean {
    return /\.(csv|tsv)$/i.test(f.path) && !f.bytes;
  }
  protected half(f: FileDiff, sign: '+' | '-'): FileDiff {
    return { ...f, lines: f.lines.filter((l) => l.sign !== (sign === '+' ? '-' : '+')) };
  }
  protected turn(): void {
    const a = this.a();
    this.a.set(this.b());
    this.b.set(a);
  }
}
@Component({
  selector: 'g-compare-side',
  imports: [Icon, Choice, Tick],
  template: `
    <section class="part"><h3>Files</h3>
      @for (f of s().files(); track f.path) {
        <button type="button" class="line" [style]="'width: 100%; min-height: 28px; margin: 0'" (click)="goTo(f.path)"><v-icon [name]="icon(f.path)" /><span class="cut" [style]="'flex: 1'">{{ f.path }}</span><span class="mono mut" [style]="'font-size: 12px'">{{ added(f) }}</span></button>
      }
    </section>
    <section class="part"><h3>Shown</h3><v-choice name="Shown" [of]="[[false, 'one below the other'], [true, 'side by side']]" [value]="s().side()" (valueChange)="s().side.set($event)" /><v-tick [value]="s().tables()" (valueChange)="s().tables.set($event)">tables as tables</v-tick></section>
    <section class="part"><h3>If they are merged</h3><p class="small">Vcol asks you when both have changed the same lines. Nothing is changed until then.</p></section>
  `,
})
export class CompareSide extends GitSide {
  protected readonly icon = iconOf;
  protected readonly added = added;
  protected readonly goTo = goTo;
  protected readonly s = computed(() => shownOf(this.page()));
}
