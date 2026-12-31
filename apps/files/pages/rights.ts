import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Shell } from '../../../packages/common/frame/shell';
import { Page } from '../../../packages/common/frame/use';
import { Icon } from '../../../packages/common/ui/icon';
import { Col, List } from '../../../packages/common/ui/list';
import { Choice, Pick, Tick } from '../../../packages/common/ui/parts';
import { aboveOf, nameOf } from '../../../packages/common/wire/link';
import type { ExplorerUse } from '../explorer';
import { Entry, Right, Rule, classes, letters, may, outside, permOf, rightsOf } from '../model';

const REACH = { this: 'only here', below: 'only below', both: 'here and below' } as const;
const EFFECT = { grant: 'may also', limit: 'no more than', deny: 'never' } as const;
interface RuleRow extends Rule {
  readonly at: string;
}
const said = (r: { readonly rights: Rule['rights'] }): string => r.rights.join(', ') || 'nothing';

/** Owner, group and rights of one entry, and the rules on top of them. */
@Component({
  selector: 'x-rights',
  imports: [Pick, List, Icon],
  template: `
    <div class="body">
      <div class="head"><h1>Rights</h1><span class="mut">of {{ shown() }}</span></div>
      @if (all.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else if (all.value(); as a) {
        <div class="line"><v-icon name="person" /><span [style]="'width: 90px'">Owner</span><v-pick name="Owner" [of]="users()" [off]="!owns()" [value]="a.e.owner" (valueChange)="owner($event, a.e.group)" /></div>
        <div class="line"><v-icon name="people" /><span [style]="'width: 90px'">Group</span><v-pick name="Group" [of]="groups()" [off]="!owns()" [value]="a.e.group" (valueChange)="owner(a.e.owner, $event)" /></div>
        <h2 [style]="'margin: 28px 0 10px'">What they may do</h2>
        <div class="box" [style]="'overflow: auto'">
          <table class="plain">
            <thead><tr><th></th><th></th>
              @for (r of names(); track r) {
                <th [style]="'text-align: center'">{{ r === 'execute' && a.e.mode === 'linux' ? (a.e.kind === 'folder' ? 'enter' : 'run') : r }}</th>
              }
            </tr></thead>
            <tbody>
              @for (w of ['Owner', 'Group', 'All others']; track w; let k = $index) {
                <tr><td>{{ w }}</td><td class="mut">{{ k === 0 ? called(a.e.owner) : k === 1 ? called(a.e.group) : '' }}</td>
                  @for (r of names(); track r) {
                    <td [style]="'text-align: center'"><input type="checkbox" [attr.aria-label]="w + ': ' + r" [checked]="sets()[k]!.has(r)" [disabled]="!edits()" (change)="turn(k, r, $any($event.target).checked)" /></td>
                  }
                </tr>
              }
            </tbody>
          </table>
        </div>
        @if (a.e.mode === 'linux') {
          <div class="line gap"><b>For Linux</b><input #m class="field mono" [style]="'width: 140px'" aria-label="As letters or a number" [disabled]="!edits()" [value]="letters(perm())" (change)="typed(m.value)" /><span class="mut">or {{ perm().toString(8) }}</span></div>
        }
        <h2 [style]="'margin: 28px 0 10px'">Rules on top of it</h2>
        <v-list [whole]="true" name="Rules" [rows]="a.rules" [cols]="cols()" [icon]="icon" [(chosen)]="chosen" none="There is none." />
      } @else {
        <p class="wait">Reading ..</p>
      }
    </div>
    <div class="foot"><span class="said">{{ foot() }}</span>
      <button type="button" class="btn" (click)="u().why(path())">Why may somebody ..?</button>
      @if (one(); as r) {
        <button type="button" class="btn" [disabled]="!edits() || r.at !== path()" (click)="drop(r)">Take the rule away</button>
      }
      <button type="button" class="btn" [disabled]="!edits()" (click)="u().newRule(path())">New rule ..</button>
      @if (perm() !== was()) {
        <button type="button" class="btn main" (click)="save()">Save</button>
      }
    </div>
  `,
})
export class Rights {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  readonly path = input.required<string>();
  protected readonly letters = letters;
  protected readonly shown = computed(() => outside(this.path()).replaceAll('/', ' / ') || this.u().fs()!.name);
  protected readonly called = (n: number): string => this.u().fs()!.called(n);
  protected readonly all = resource({
    params: () => ({ path: this.path(), f: this.u().fs()?.facts() }),
    loader: async ({ params: p }) => {
      const fs = this.u().fs()!;
      const above: string[] = [];
      for (let x = p.path; x !== '/'; x = aboveOf(x) || '/') above.push(aboveOf(x) || '/');
      const rules = async (at: string): Promise<readonly RuleRow[]> => (await fs.ask<readonly Rule[]>({ do: 'rules', path: at }).catch(() => [])).map((r) => ({ ...r, at }));
      // rules of folders above count here, too, when they reach below
      const [e, own, ...higher] = await Promise.all([fs.ask<Entry>({ do: 'stat', path: p.path }), rules(p.path), ...above.map(rules)]);
      return { e: e as Entry, rules: [...(own as readonly RuleRow[]).filter((r) => r.reach !== 'below' || (e as Entry).kind === 'folder'), ...(higher as readonly (readonly RuleRow[])[]).flat().filter((r) => r.reach !== 'this')] };
    },
  });
  protected readonly was = computed(() => (this.all.value()?.e.perm ?? 0) % 0o10000);
  protected readonly perm = linkedSignal(() => this.was());
  private readonly e = computed(() => this.all.value()?.e);
  protected readonly names = computed(() => rightsOf(this.e()?.mode ?? 'linux'));
  protected readonly sets = computed(() => classes({ ...this.e()!, perm: this.perm() }));
  protected readonly edits = computed(() => this.u().changes() && !!this.e() && may(this.e()!, 'write-acl'));
  protected readonly owns = computed(() => this.u().changes() && !!this.e() && may(this.e()!, 'own'));
  protected readonly users = computed(() => this.u().fs()!.people().filter((p) => p.kind === 'user').map((p) => [p.id, p.name] as const));
  protected readonly groups = computed(() => this.u().fs()!.people().filter((p) => p.kind === 'group' || p.kind === 'everybody').map((p) => [p.id, p.name] as const));
  protected readonly chosen = signal<ReadonlySet<RuleRow>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  protected readonly icon = (r: RuleRow) => (this.u().fs()!.people().find((p) => p.id === r.principal)?.kind === 'user' ? ('person' as const) : ('people' as const));
  protected readonly cols = computed<readonly Col<RuleRow>[]>(() => [
    { title: 'Who', text: (r) => this.called(r.principal) },
    { title: 'Rule', width: 160, text: (r) => `${r.effect}: ${EFFECT[r.effect]}` },
    { title: 'What', grow: 2, text: said },
    { title: 'Holds', width: 130, look: 'mut', text: (r) => REACH[r.reach] },
    { title: 'Set on', width: 160, look: 'mut', text: (r) => (r.at === this.path() ? 'here' : r.at === '/' ? 'the first folder' : outside(r.at)) },
  ]);
  protected readonly foot = computed(() => (!this.e() ? '' : !may(this.e()!, 'write-acl') ? `You may look at these rights, not change them` : this.u().changes() ? 'A "deny" always wins' : 'Switch to "Change" at the top right to change them'));
  constructor() {
    effect(() => this.u().status.set(`Rights of ${nameOf(this.path()) || this.u().fs()?.name}`));
  }
  protected turn(k: number, r: Right, on: boolean): void {
    this.perm.set(permOf(this.e()!.mode, this.perm(), k, r, on));
  }
  protected typed(t: string): void {
    const s = t.trim();
    // the bits above the nine letters stay
    const high = this.perm() - (this.perm() % 512);
    if (/^[0-7]{3}$/.test(s)) this.perm.set(high + parseInt(s, 8));
    else if (/^([r-][w-][x-]){3}$/.test(s)) this.perm.set(high + parseInt([...s].map((c) => (c === '-' ? '0' : '1')).join(''), 2));
    else this.shell.say('Nine letters such as rw-r-----, or three digits such as 640');
  }
  protected async save(): Promise<void> {
    await this.u().does({ do: 'perm', path: this.path(), mode: this.e()!.mode, perm: this.perm() }, 'The rights are changed');
    this.all.reload();
  }
  protected async owner(owner: number, group: number): Promise<void> {
    await this.u().does({ do: 'owner', path: this.path(), owner, group }, 'It belongs to somebody else now');
    this.all.reload();
  }
  protected async drop(r: RuleRow): Promise<void> {
    await this.u().does({ do: 'rule_remove', path: r.at, id: r.id }, 'The rule is gone');
    this.all.reload();
  }
}

/** Rights that are chosen on the page of a new rule and ticked in the right pane. */
const picks = new WeakMap<Page, ReturnType<typeof signal<ReadonlySet<Right>>>>();
export function pickOf(p: Page): ReturnType<typeof signal<ReadonlySet<Right>>> {
  let s = picks.get(p);
  if (!s) picks.set(p, (s = signal<ReadonlySet<Right>>(new Set(['read', 'read-meta', 'discover']))));
  return s;
}
@Component({
  selector: 'x-new-rule',
  imports: [Pick, List, Choice],
  template: `
    <div class="body">
      <div class="head"><h1>Rules</h1><span class="mut">of {{ shown() }}</span></div>
      <v-list [whole]="true" name="Rules" [height]="40" [rows]="rules.value() ?? []" [cols]="cols" [picks]="false" none="There is none yet." />
      <h2 [style]="'margin: 28px 0 10px'">New rule</h2>
      <div class="line"><span [style]="'width: 90px'">For</span><v-pick name="For" [of]="people()" [(value)]="who" /></div>
      <h3 [style]="'margin: 18px 0 6px'">Kind</h3>
      <v-choice name="Kind" [of]="[['grant', 'grant: may also', 'something more than owner, group and others have'], ['limit', 'limit: no more than', 'whatever else gives them something'], ['deny', 'deny: never', 'this always wins']]" [(value)]="effect" />
      <h3 [style]="'margin: 18px 0 6px'">Holds</h3>
      <v-choice name="Holds" [of]="[['both', 'here and below'], ['this', 'only here'], ['below', 'only below']]" [(value)]="reach" />
      <p class="small gap">What it is about is ticked at the right.</p>
    </div>
    <div class="foot"><span class="said">Nothing has changed yet</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!who() || (!rights()().size && effect() !== 'limit')" (click)="go()">Make the rule</button></div>
  `,
})
export class NewRule {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  readonly path = input.required<string>();
  protected readonly shown = computed(() => outside(this.path()).replaceAll('/', ' / ') || this.u().fs()!.name);
  protected readonly rules = resource({ params: () => this.path(), loader: ({ params: path }) => this.u().fs()!.ask<readonly Rule[]>({ do: 'rules', path }) });
  protected readonly people = computed(() => [[0, 'choose ..'] as const, ...this.u().fs()!.people().map((p) => [p.id, p.name] as const)]);
  protected readonly who = signal(0);
  protected readonly effect = signal<Rule['effect']>('grant');
  protected readonly reach = signal<Rule['reach']>('both');
  private readonly page = this.shell.now()!;
  protected readonly rights = () => pickOf(this.shell.pages().find((p) => p.key === `rule:${this.path()}`) ?? this.page);
  protected readonly cols: readonly Col<Rule>[] = [
    { title: 'Who', text: (r) => this.u().fs()!.called(r.principal) },
    { title: 'Rule', width: 160, text: (r) => `${r.effect}: ${EFFECT[r.effect]}` },
    { title: 'What', grow: 2, text: said },
    { title: 'Holds', width: 140, look: 'mut', text: (r) => REACH[r.reach] },
  ];
  constructor() {
    effect(() => this.u().status.set(`New rule on ${this.shown()}`));
  }
  protected async go(): Promise<void> {
    if (!(await this.u().does({ do: 'rule_add', path: this.path(), principal: this.who(), effect: this.effect(), rights: [...this.rights()()], reach: this.reach() }, 'The rule holds now'))) return;
    this.close();
    this.u().rights(this.path());
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
}
@Component({
  selector: 'x-rule-side',
  imports: [Tick],
  template: `
    @for (g of groups; track g[0]) {
      <section class="part"><h3>{{ g[0] }}</h3><div [style]="'display: grid; grid-template-columns: 1fr 1fr'">
        @for (r of g[1]; track r) {
          <v-tick [value]="set()().has(r)" (valueChange)="turn(r)">{{ r }}</v-tick>
        }
      </div></section>
    }
    <section class="part"><p class="small">"export" is needed to save a file outside. "discover" shows the name in a list.</p></section>
  `,
})
export class RuleSide {
  readonly u = input.required<ExplorerUse>();
  readonly page = input.required<Page>();
  protected readonly set = computed(() => pickOf(this.page()));
  protected readonly groups: readonly (readonly [string, readonly Right[]])[] = [
    ['Files', ['read', 'write', 'append', 'delete', 'execute', 'export']],
    ['About files', ['read-meta', 'write-meta', 'rename', 'lock', 'discover']],
    ['Rights', ['read-acl', 'write-acl', 'delegate', 'audit', 'own']],
  ];
  protected turn(r: Right): void {
    this.set().update((s) => {
      const n = new Set(s);
      if (!n.delete(r)) n.add(r);
      return n;
    });
  }
}
@Component({
  selector: 'x-rights-side',
  template: `
    @if (short()) {
      <section class="part"><h3>What {{ u().fs()!.user() }} may do</h3><p>{{ mine() }}</p></section>
      <section class="part"><button type="button" class="btn" (click)="u().rights(path())">Show all rights</button><button type="button" class="link gap" (click)="u().why(path())">Why may somebody ..?</button></section>
    } @else {
      <section class="part"><h3>In this order</h3>
        @for (s of steps; track s) {
          <div class="line" [style]="'margin: 0; min-height: 30px; align-items: baseline'"><b class="mut">{{ $index + 1 }}</b><span>{{ s }}</span></div>
        }
      </section>
      <section class="part"><b>A "deny" always wins.</b><p class="small">It does not matter in which order the rules were made.</p></section>
      @if (path() !== '/') {
        <section class="part"><h3>Comes from above</h3><p class="small">Rules of folders above hold here, too, when they reach below.</p><button type="button" class="link" (click)="u().rights(above())">Go to {{ name() }}</button></section>
      }
    }
  `,
})
export class RightsSide {
  readonly u = input.required<ExplorerUse>();
  readonly path = input.required<string>();
  readonly short = input(false);
  protected readonly steps = ['the rights of owner, group, others', 'plus every "grant"', 'but no more than each "limit"', 'without everything in a "deny"'];
  protected readonly above = computed(() => aboveOf(this.path()) || '/');
  protected readonly name = computed(() => nameOf(this.above()) || this.u().fs()!.name);
  protected readonly mine = computed(() => this.u().fs()!.item(this.path())?.rights.join(', ') || 'nothing');
}

interface Step {
  readonly name: string;
  readonly from: string;
  readonly rights: readonly (Right | 'all')[] | null;
  readonly what: 'base' | 'grant' | 'limit' | 'deny' | 'sum';
}
const ASKED: readonly Right[] = ['read', 'write', 'delete', 'own'];
/** What one person may do, and through what. */
@Component({
  selector: 'x-why',
  imports: [Pick, List],
  template: `
    <div class="body">
      <div class="head"><h1>Why?</h1><span class="mut">what one person may do, and through what</span></div>
      <div class="line"><span>What may</span><v-pick name="Who" [of]="people()" [(value)]="w" /><span>do with</span><input #p class="field" [style]="'width: 300px'" aria-label="File" [value]="shown()" (change)="at.set('/' + p.value.trim())" /></div>
      @if (all.error(); as e) {
        <p class="amb gap">{{ e.message }}</p>
      } @else if (all.value(); as a) {
        <div class="note plain"><b>{{ told() }}</b><span>{{ through() }}</span></div>
        <v-list [whole]="true" name="Steps" [height]="42" [rows]="a.steps" [cols]="cols" [icon]="icon" [picks]="false" />
      } @else {
        <p class="wait">Working it out ..</p>
      }
    </div>
    <div class="foot"><span class="said">The answer is worked out by the same code that guards the files</span><button type="button" class="btn" (click)="u().rights(at())">Rights of this file</button></div>
  `,
})
export class Why {
  readonly u = input.required<ExplorerUse>();
  readonly path = input.required<string>();
  readonly who = input.required<string>();
  protected readonly at = linkedSignal(() => this.path());
  protected readonly w = linkedSignal(() => this.who());
  protected readonly shown = computed(() => outside(this.at()));
  protected readonly people = computed(() => this.u().fs()!.people().filter((p) => p.kind === 'user').map((p) => [p.name, p.name] as const));
  protected readonly all = resource({
    params: () => ({ at: this.at(), who: this.w() }),
    loader: async ({ params: p }) => {
      const r = await this.u().fs()!.ask<{ rights: readonly (Right | 'all')[]; class: 'owner' | 'group' | 'others'; of_class: readonly (Right | 'all')[]; grant: readonly (Right | 'all')[]; limit: readonly (Right | 'all')[]; deny: readonly (Right | 'all')[] }>({ do: 'why', path: p.at, who: p.who });
      const steps: Step[] = [{ name: { owner: `${p.who} is the owner`, group: `${p.who} is in the group`, others: `${p.who} is one of all others` }[r.class], from: 'the rights of the file', rights: r.of_class, what: 'base' }];
      if (r.grant.length) steps.push({ name: `Rules that grant: ${r.grant.join(', ')}`, from: 'this file or folders above', rights: r.grant, what: 'grant' });
      if (!r.limit.includes('all')) steps.push({ name: `Rules that limit to: ${r.limit.join(', ') || 'nothing'}`, from: 'this file or folders above', rights: r.limit, what: 'limit' });
      if (r.deny.length) steps.push({ name: `Rules that deny: ${r.deny.join(', ')}`, from: 'this file or folders above', rights: r.deny, what: 'deny' });
      steps.push({ name: 'Together', from: '', rights: r.rights, what: 'sum' });
      return { r, steps };
    },
  });
  protected readonly told = computed(() => {
    const r = this.all.value()!.r.rights;
    const has = ASKED.filter((x) => r.includes('all') || r.includes(x));
    const not = ASKED.filter((x) => !has.includes(x));
    const words = (l: readonly string[]): string => l.join(' and ');
    return !has.length ? `${this.w()} may do nothing with it.` : `${this.w()} may ${words(has)} this${not.length ? `, but not ${words(not)} it` : ''}.`;
  });
  protected readonly through = computed(() => {
    const g = this.u().fs()!.groupsOf(this.u().fs()!.people().find((p) => p.name === this.w())?.id ?? 0);
    return g.length ? `${this.w()} is in the group${g.length > 1 ? 's' : ''} ${g.join(', ')}.` : `${this.w()} is in no group.`;
  });
  protected readonly icon = (s: Step) => ({ base: 'people', grant: 'plus', limit: 'lock', deny: 'cross', sum: 'tick' } as const)[s.what];
  private readonly yes = (r: Right) => (s: Step): string => {
    const has = !!s.rights && (s.rights.includes('all') || s.rights.includes(r));
    return s.what === 'deny' ? (has ? 'never' : '') : s.what === 'grant' ? (has ? 'yes' : '') : has ? 'yes' : 'no';
  };
  protected readonly cols: readonly Col<Step>[] = [{ title: 'Step', grow: 3, text: (s) => s.name }, { title: 'From', grow: 2, look: 'mut', text: (s) => s.from }, ...ASKED.map((r) => ({ title: r, width: 90, text: this.yes(r) }))];
  constructor() {
    effect(() => {
      if (this.all.hasValue()) this.u().status.set(this.told());
    });
  }
}
