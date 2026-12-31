import { Component, computed, effect, inject, input, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { Shell } from '../../../packages/common/frame/shell';
import { askText } from '../../../packages/common/ui/ask';
import { chooseFile } from '../../../packages/common/ui/files';
import { Choice, RowOf, Rows } from '../../../packages/common/ui/parts';
import type { Place } from '../../../packages/common/wire/link';
import type { ExplorerUse } from '../explorer';
import type { PermMode } from '../model';

@Component({
  selector: 'x-make',
  imports: [Rows, Choice],
  template: `
    <div class="body">
      <div class="head"><h1>New file system</h1><span class="mut">folders, files and their rights in one file</span></div>
      <v-rows [of]="rows()" [key]="150" />
      <h2 [style]="'margin: 28px 0 10px'">How fine are the rights?</h2>
      <v-choice name="How fine are the rights" [of]="[['linux', 'Like Linux', 'read, write, run for owner, group and others. Enough for most.'], ['mask8', '8 rights for each', 'read, write, append, delete, execute, export, write-acl, audit'], ['mask16', 'All 16 rights for each', 'for offices and authorities']]" [(value)]="mode" />
      <p class="mut gap">Rules for single people are possible with all three.</p>
      <h2 [style]="'margin: 28px 0 10px'">Older states</h2>
      <div class="line"><span>Keep of each file</span><input #k class="field" [style]="'width: 100px'" type="number" min="0" max="1000" aria-label="Keep of each file" [value]="keep()" (input)="keep.set(+k.value)" /><span class="mut">0: none</span></div>
    </div>
    <div class="foot"><span class="said">This cannot be changed later: how fine the rights are</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!at() || busy()" (click)="go()">Make</button></div>
  `,
})
export class MakeFs {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly at = signal<Place | null>(null);
  protected readonly user = signal('');
  protected readonly mode = signal<PermMode>('linux');
  protected readonly keep = signal(20);
  protected readonly busy = signal(false);
  protected readonly rows = computed<readonly RowOf[]>(() => [
    { icon: 'drive', name: 'File', value: this.at() ? [this.shell.folderName(this.at()!.folder), ...this.at()!.path.split('/')].join(' / ') : 'choose where ..', now: true, run: () => this.where() },
    { icon: 'person', name: 'First user', value: this.user() || 'give a name ..', note: 'owns everything at the beginning', run: () => this.name() },
  ]);
  constructor() {
    effect(() => this.u().status.set('Nothing is written yet'));
  }
  private async where(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'New file system', want: 'new', first: 'files.vcol', end: '.vcol', button: 'Take this' });
    if (p) this.at.set(p);
  }
  private async name(): Promise<void> {
    const n = await askText(this.shell, { title: 'The first user', value: this.user(), note: 'Small letters, no spaces.', button: 'Take it' });
    if (n && /^\S+$/.test(n)) this.user.set(n);
  }
  protected async go(): Promise<void> {
    if (!this.user()) await this.name();
    if (!this.user()) return;
    this.busy.set(true);
    const at = this.at()!;
    const ok = await this.shell.try(() => this.u().link.use('fs', at, { do: 'make', mode: this.mode(), first: this.user(), keep: this.keep() }).then(() => true));
    this.busy.set(false);
    if (!ok) return;
    this.close();
    await this.shell.try(() => this.u().openFile(at));
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
}
@Component({
  selector: 'x-make-side',
  template: `
    <section class="part"><h3>Like Linux</h3><p>the group reads, all others nothing</p><p class="small">Fits when you use it as a folder on Linux.</p></section>
    <section class="part"><h3>8 rights</h3><p>writing without deleting</p><p class="small">Somebody may write, but not delete.</p></section>
    <section class="part"><h3>16 rights</h3><p>also rights over rights</p><p class="small">Also who may see rights, pass them on, or read the audit trail.</p></section>
  `,
})
export class MakeFsSide {}
