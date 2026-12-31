import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { count, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Col, List } from '../../../packages/common/ui/list';
import { Kv, Pick, Seg } from '../../../packages/common/ui/parts';
import type { ExplorerUse } from '../explorer';
import type { Somebody } from '../model';

@Component({
  selector: 'x-people',
  imports: [List, Seg],
  template: `
    <div class="view-main" [style]="'padding-top: 14px'">
      <div class="head"><h1>People and groups</h1><span class="mut">of this file system</span></div>
      <div class="line" [style]="'flex: none; justify-content: space-between; margin-bottom: 16px'"><v-seg name="Kind" [of]="[['', 'All'], ['user', 'Users'], ['group', 'Groups'], ['role', 'Roles']]" [width]="86" [(value)]="kind" /><button type="button" class="btn main" [disabled]="!u().changes()" (click)="u().newPerson()">New ..</button></div>
      <v-list [style]="'flex: 1'" name="People" [rows]="shown()" [cols]="cols()" [icon]="icon" [(chosen)]="chosen" none="Nobody is listed. Only somebody who looks after rights may see all names." />
    </div>
    <div class="foot"><span class="said">These names are only for this file system, not for the computer</span></div>
  `,
})
export class People {
  readonly u = input.required<ExplorerUse>();
  protected readonly kind = signal('');
  protected readonly chosen = signal<ReadonlySet<Somebody>>(new Set());
  private readonly all = computed(() => (this.u().fs()?.people() ?? []).filter((p) => p.kind !== 'everybody'));
  protected readonly shown = computed(() => this.all().filter((p) => !this.kind() || p.kind === this.kind()));
  protected readonly icon = (p: Somebody) => (p.kind === 'user' ? ('person' as const) : p.kind === 'group' ? ('people' as const) : ('lock' as const));
  protected readonly cols = computed<readonly Col<Somebody>[]>(() => {
    const fs = this.u().fs()!;
    const members = fs.facts()!.members;
    return [
      { title: 'Name', text: (p) => p.name, order: (a, b) => a.name.localeCompare(b.name) },
      { title: 'Kind', width: 100, look: 'mut', text: (p) => p.kind },
      { title: 'Belongs to', grow: 2, text: (p) => (p.kind === 'user' ? fs.groupsOf(p.id).join(', ') : plural(members.filter((m) => m.of === p.id).length, 'member')) },
      { title: 'Tenant', width: 130, look: 'mut', text: (p) => this.u().tenants().find((t) => t.id === p.tenant)?.name ?? '' },
      { title: 'State', width: 110, text: (p) => (p.kind === 'user' ? (p.suspended ? 'stopped' : 'active') : '') },
    ];
  });
  constructor() {
    effect(() => {
      const c = [...this.chosen()][0];
      if (c) this.u().person.set(c.id);
    });
    effect(() => {
      const n = (k: string): number => this.all().filter((p) => p.kind === k).length;
      this.u().status.set(`${plural(n('user'), 'user')}, ${plural(n('group'), 'group')}, ${plural(n('role'), 'role')}`);
    });
  }
}

@Component({
  selector: 'x-person-side',
  imports: [Kv],
  template: `
    @if (it(); as p) {
      <section class="part"><h3>{{ p.kind }}</h3><v-kv [of]="[['Number', '' + p.id], ['Tenant', tenant()], ['Owns', owns.value() === undefined ? '..' : count(owns.value()!) + ' files']]" /></section>
      <section class="part"><h3>Member of</h3>
        @for (g of of(); track g.of) {
          <div class="line" [style]="'margin: 0; justify-content: space-between; min-height: 28px'"><span>{{ called(g.of) }}</span><button type="button" class="link" [disabled]="!u().changes()" (click)="out(p.id, g.of)">take out</button></div>
        } @empty {
          <p class="small">None.</p>
        }
        <button type="button" class="link" [disabled]="!u().changes()" (click)="add($event, p.id)">Add to a group ..</button>
      </section>
      @if (p.kind !== 'user') {
        <section class="part"><h3>Who is in it</h3>
          @for (m of has(); track m.member) {
            <div class="line" [style]="'margin: 0; justify-content: space-between; min-height: 28px'"><span>{{ called(m.member) }}</span><button type="button" class="link" [disabled]="!u().changes()" (click)="out(m.member, p.id)">take out</button></div>
          } @empty {
            <p class="small">Nobody.</p>
          }
        </section>
      } @else {
        <section class="part"><h3>{{ p.suspended ? 'Stopped' : 'Stop for a while' }}</h3><p class="small">A stopped user has no rights at all. The files stay as they are.</p><button type="button" class="btn" [disabled]="!u().changes()" (click)="stop(p)">{{ p.suspended ? 'Let ' + p.name + ' in again' : 'Stop ' + p.name }}</button></section>
      }
    }
  `,
})
export class PersonSide {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly count = count;
  protected readonly called = (n: number): string => this.u().fs()!.called(n);
  protected readonly it = computed(() => this.u().fs()!.people().find((p) => p.id === this.u().person()));
  private readonly members = computed(() => this.u().fs()!.facts()!.members);
  protected readonly of = computed(() => this.members().filter((m) => m.member === this.u().person()));
  protected readonly has = computed(() => this.members().filter((m) => m.of === this.u().person()));
  protected readonly tenant = computed(() => this.u().tenants().find((t) => t.id === this.it()?.tenant)?.name ?? 'none');
  protected readonly owns = resource({ params: () => this.it()?.id, loader: async ({ params: owner }) => (await this.u().fs()!.ask<{ files: number }>({ do: 'owned', owner })).files });
  protected out(member: number, of: number): void {
    void this.u().does({ do: 'member_remove', member, of }, `${this.called(member)} is no longer in ${this.called(of)}`);
  }
  protected add(e: MouseEvent, member: number): void {
    const in_ = new Set(this.of().map((g) => g.of));
    const all = this.u().fs()!.people().filter((p) => (p.kind === 'group' || p.kind === 'role') && p.id !== member && !in_.has(p.id));
    this.shell.menu(e, all.map((g) => ({ label: g.name, icon: g.kind === 'role' ? 'lock' : 'people', run: () => this.u().does({ do: 'member_add', member, of: g.id }, `${this.called(member)} is in ${g.name}`) })));
  }
  protected stop(p: Somebody): void {
    void this.u().does({ do: 'user_suspend', who: p.id, suspended: !p.suspended }, `${p.name} is ${p.suspended ? 'in again' : 'stopped'}`);
  }
}

@Component({
  selector: 'x-new-person',
  imports: [Seg, Pick],
  template: `
    <div class="body">
      <div class="head"><h1>New user, group or role</h1></div>
      <v-seg name="Kind" [of]="[['user', 'User'], ['group', 'Group'], ['role', 'Role']]" [width]="100" [(value)]="kind" />
      <div [style]="'margin-top: 20px'">
        <div class="line"><b [style]="'width: 130px'">Name</b><input #n class="field" [style]="'width: 300px'" autofocus aria-label="Name" [value]="name()" (input)="name.set(n.value)" (keydown.enter)="go()" /><span class="mut">small letters, no spaces</span></div>
        <div class="line"><b [style]="'width: 130px'">In the group</b><v-pick name="Group" [of]="groups()" [(value)]="group" /><span class="mut">more groups can be added later</span></div>
        <div class="line"><b [style]="'width: 130px'">Tenant</b><v-pick name="Tenant" [of]="tenants()" [(value)]="tenant" /><span class="mut">a tenant has its own limits of room</span></div>
      </div>
      @if (kind() === 'user') {
        <h2 [style]="'margin: 28px 0 8px'">This will be possible</h2>
        <p>{{ group() ? 'What the group ' + called(group()) + ' may do, and what all others may do.' : 'Only what all others may do.' }}</p>
      }
    </div>
    <div class="foot"><span class="said">Nothing is made yet</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!ok()" (click)="go()">Make the {{ kind() }}</button></div>
  `,
})
export class NewPerson {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly kind = signal<'user' | 'group' | 'role'>('user');
  protected readonly name = signal('');
  protected readonly group = signal(0);
  protected readonly tenant = signal(0);
  protected readonly called = (n: number): string => this.u().fs()!.called(n);
  protected readonly ok = computed(() => /^\S+$/.test(this.name()) && !this.u().fs()!.people().some((p) => p.name === this.name()));
  protected readonly groups = computed(() => [[0, 'none'] as const, ...this.u().fs()!.people().filter((p) => p.kind === 'group').map((p) => [p.id, p.name] as const)]);
  protected readonly tenants = computed(() => [[0, 'none'] as const, ...this.u().tenants().map((t) => [t.id, t.name] as const)]);
  constructor() {
    effect(() => this.u().status.set(`New ${this.kind()}`));
  }
  protected async go(): Promise<void> {
    if (!this.ok()) return;
    const fs = this.u().fs()!;
    const r = await this.shell.try(async () => {
      const made = await fs.ask<{ id: number }>({ do: 'user_add', name: this.name(), kind: this.kind(), ...(this.tenant() ? { tenant: this.tenant() } : {}) });
      if (this.group()) await fs.ask({ do: 'member_add', member: made.id, of: this.group() });
      return made;
    });
    await this.u().again();
    if (!r) return;
    this.u().person.set(r.id);
    this.close();
    this.u().showPeople();
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
}
