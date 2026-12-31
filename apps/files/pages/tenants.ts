import { Component, computed, effect, inject, input, signal } from '@angular/core';
import { count, plural, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { ask, askText } from '../../../packages/common/ui/ask';
import { Meter } from '../../../packages/common/ui/parts';
import type { ExplorerUse } from '../explorer';

const MB = 1e6;
@Component({
  selector: 'x-tenants',
  imports: [Meter],
  template: `
    <div class="body">
      <div class="head"><h1>Tenants</h1><span class="mut">separate houses in one file system, each with its limit</span></div>
      <table class="plain">
        <thead><tr><th>Name</th><th>Room</th><th [style]="'width: 240px'"></th><th>Files</th><th>State</th></tr></thead>
        <tbody>
          @for (t of u().tenants(); track t.id) {
            <tr tabindex="0" [style.background]="t.id === u().tenant() ? 'var(--cho)' : null" (click)="u().tenant.set(t.id)" (keydown.enter)="u().tenant.set(t.id)"><td>{{ t.name }}</td><td>{{ size(t.bytes) }}{{ t.bytes_most ? ' of ' + size(t.bytes_most) : '' }}</td><td><v-meter name="Room" [part]="t.bytes" [all]="t.bytes_most" /></td><td>{{ count(t.entries) }}{{ t.entries_most ? ' of ' + count(t.entries_most) : '' }}</td><td>{{ t.suspended ? 'stopped' : 'open' }}</td></tr>
          } @empty {
            <tr><td class="mut">There is none.</td><td></td><td></td><td></td><td></td></tr>
          }
        </tbody>
      </table>
      <p class="small gap">A tenant that is full can still read and delete. Writing more is refused.</p>
    </div>
    <div class="foot"><span class="said">Users of one tenant never see the names of another</span><button type="button" class="btn" [disabled]="!u().changes()" (click)="make()">New tenant ..</button></div>
  `,
})
export class Tenants {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly size = size;
  protected readonly count = count;
  constructor() {
    effect(() => this.u().status.set(plural(this.u().tenants().length, 'tenant')));
  }
  protected async make(): Promise<void> {
    const name = await askText(this.shell, { title: 'New tenant', note: 'Its limits are set afterwards, at the right.', button: 'Make it' });
    if (name) await this.u().does({ do: 'tenant_add', name }, `${name} is there`);
  }
}
@Component({
  selector: 'x-tenant-side',
  template: `
    @if (it(); as t) {
      <section class="part"><h3>Limits</h3><label class="line"><span [style]="'flex: 1'">Room, in MB</span><input #b class="field" [style]="'width: 130px'" type="number" min="0" [value]="t.bytes_most / 1e6 || ''" /></label><label class="line" [style]="'margin-bottom: 10px'"><span [style]="'flex: 1'">Files and folders</span><input #e class="field" [style]="'width: 130px'" type="number" min="0" [value]="t.entries_most || ''" /></label><button type="button" class="btn" [disabled]="!u().changes()" (click)="limits(+b.value, +e.value)">Take these</button><p class="small gap">Empty: no limit.</p></section>
      <section class="part"><h3>People</h3><p>{{ people() }}</p><button type="button" class="link" (click)="u().showPeople()">Show them</button></section>
      <section class="part"><h3>{{ t.suspended ? 'Stopped' : 'Stop for a while' }}</h3><p class="small">Nobody of {{ t.name }} can do anything until you let them in again.</p><button type="button" class="btn" [disabled]="!u().changes()" (click)="stop(!t.suspended)">{{ t.suspended ? 'Let them in' : 'Stop ' + t.name }}</button></section>
      <section class="part"><button type="button" class="link amb" [disabled]="!u().changes() || !!t.entries || busy()" (click)="remove()">Take the tenant away ..</button><p class="small">Only when nothing belongs to it any more.</p></section>
    }
  `,
})
export class TenantSide {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly busy = signal(false);
  protected readonly it = computed(() => this.u().tenants().find((t) => t.id === this.u().tenant()));
  protected readonly people = computed(() => {
    const l = this.u().fs()!.people().filter((p) => p.tenant === this.u().tenant());
    return `${plural(l.filter((p) => p.kind === 'user').length, 'user')}, ${plural(l.filter((p) => p.kind === 'group').length, 'group')}`;
  });
  protected limits(mb: number, entries_most: number): void {
    void this.u().does({ do: 'tenant_limits', id: this.it()!.id, bytes_most: Math.round(mb * MB), entries_most }, 'The limits hold now');
  }
  protected stop(suspended: boolean): void {
    void this.u().does({ do: 'tenant_suspend', id: this.it()!.id, suspended }, suspended ? 'Nobody of them gets in now' : 'They are in again');
  }
  protected async remove(): Promise<void> {
    const t = this.it()!;
    if ((await ask(this.shell, `Take the tenant ${t.name} away?`, ['Its users stay, without a tenant.'], [['Keep it'], ['Take it away', true]])) !== 1) return;
    this.busy.set(true);
    if (await this.u().does({ do: 'tenant_remove', id: t.id }, `${t.name} is gone`)) this.u().tenant.set(0);
    this.busy.set(false);
  }
}
