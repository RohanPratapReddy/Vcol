import { Component, computed, inject, input, signal } from '@angular/core';
import { count } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Col, List } from '../../../packages/common/ui/list';
import { Win } from '../../../packages/common/ui/win';
import { Dataset, Fn } from '../model';

const used: string[] = [];
/** All functions, by group, with what each needs. */
@Component({
  selector: 'd-functions',
  imports: [Win, List],
  template: `
    <v-win title="Functions" [width]="1040" (closed)="shell.shut()">
      <div class="line"><input #q class="field" [style]="'flex: 1'" type="search" placeholder="Find by name or by what it does" aria-label="Find a function" [value]="text()" (input)="text.set(q.value)" (keydown.enter)="take()" /><span class="mut">{{ count(all().length) }} functions</span></div>
      <div class="gap" [style]="'display: grid; grid-template-columns: 200px 1fr 300px; gap: 20px; height: 440px'">
        <div [style]="'overflow: auto'">
          @for (g of groups(); track g[0]) {
            <button type="button" class="stepline" [class.now]="g[0] === group()" (click)="group.set(g[0])"><span class="cut">{{ g[0] }}</span><span class="mut">{{ count(g[1]) }}</span></button>
          }
        </div>
        <v-list name="Functions" bare [height]="32" [rows]="fits()" [cols]="cols" [(chosen)]="chosen" (opened)="take($event)" none="No function fits." />
        <div [style]="'overflow: auto'">
          @if (one(); as f) {
            <h2>{{ f.name }}</h2><p class="lines">{{ f.text }}</p>
            <h3 class="gap">What it needs</h3>
            @for (a of f.args; track $index) {
              <p>{{ a.name }} <span class="mut">{{ a.type }}{{ a.optional ? ', may be left out' : '' }}{{ a.repeat ? ', and more' : '' }}</span></p>
            }
            <p class="mut gap">It gives: {{ f.returns }}</p>
          }
        </div>
      </div>
      <ng-container foot><span class="said">Up and Down choose, Enter puts it in, Escape closes</span><button type="button" class="btn" (click)="shell.shut()">Cancel</button><button type="button" class="btn main" [disabled]="!one()" (click)="take()">Put it in</button></ng-container>
    </v-win>
  `,
})
export class Functions {
  readonly d = input.required<Dataset>();
  protected readonly shell = inject(Shell);
  protected readonly count = count;
  protected readonly text = signal('');
  protected readonly group = signal('All');
  protected readonly chosen = signal<ReadonlySet<Fn>>(new Set());
  protected readonly all = computed(() => this.d().catalog()?.functions ?? []);
  protected readonly groups = computed<readonly (readonly [string, number])[]>(() => {
    const n = new Map<string, number>();
    for (const f of this.all()) n.set(f.group, (n.get(f.group) ?? 0) + 1);
    return [...(used.length ? [['Used last', used.length] as const] : []), ['All', this.all().length], ...n];
  });
  protected readonly fits = computed(() => {
    const q = this.text().trim().toLowerCase();
    const in_ = this.all().filter((f) => q || this.group() === 'All' || (this.group() === 'Used last' ? used.includes(f.name) : f.group === this.group()));
    if (!q) return in_;
    const name = in_.filter((f) => f.name.toLowerCase().includes(q)).sort((a, b) => Number(b.name.toLowerCase().startsWith(q)) - Number(a.name.toLowerCase().startsWith(q)));
    return [...name, ...in_.filter((f) => !name.includes(f) && f.text.toLowerCase().includes(q))];
  });
  protected readonly one = computed(() => [...this.chosen()][0] ?? this.fits()[0] ?? null);
  protected readonly cols: readonly Col<Fn>[] = [{ title: 'Name', text: (f) => f.name, look: 'mono', width: 150 }, { title: 'What it does', text: (f) => f.text, look: 'mut' }];
  protected take(f = this.one()): void {
    if (!f) return;
    if (!used.includes(f.name)) used.unshift(f.name);
    used.length = Math.min(used.length, 12);
    this.shell.shut(f);
  }
}
