import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Page } from '../frame/use';
import { LendSide } from '../frame/lend';
import { count, day, plural, size, sum } from '../data';
import { Shell } from '../frame/shell';
import { Icon } from '../ui/icon';
import { Choice, Kv, Tick } from '../ui/parts';
import { Win } from '../ui/win';
import { NOW, Version, did } from './family';
import { Going } from './going';
import type { VersionsPlace } from './place';

const MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];
function week(d: Date): number {
  const t = new Date(Date.UTC(d.getFullYear(), d.getMonth(), d.getDate()));
  t.setUTCDate(t.getUTCDate() + 4 - (t.getUTCDay() || 7));
  return Math.ceil(((t.getTime() - Date.UTC(t.getUTCFullYear(), 0, 1)) / 86400e3 + 1) / 7);
}

/** The file as it is now becomes a version with a name. */
@Component({
  selector: 'v-ver-keep',
  imports: [Going, LendSide, Choice, Tick, Kv],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="body">
      <div class="head"><h1>Keep {{ f.name }} as it is now</h1><span class="mut">so you can come back to it, compare, or read it later</span></div>
      <h3>Name of the {{ f.word }}</h3>
      <input #n class="field" [style]="'width: 560px; max-width: 100%; margin: 8px 0'" autofocus aria-label="Name" [value]="name()" (input)="name.set(n.value)" (keydown.enter)="keep()" />
      <div class="line"><span class="mut">or one of these</span>
        @for (s of some; track s) {
          <button type="button" class="btn" (click)="name.set(s)">{{ s }}</button>
        }
      </div>
      <h3 [style]="'margin: 24px 0 8px'">Note</h3>
      <textarea #t class="field" [style]="'width: 100%; height: 84px; padding: 10px 14px'" aria-label="Note" [value]="note()" (input)="note.set(t.value)"></textarea>
      <h3 [style]="'margin: 24px 0 8px'">By</h3>
      <input #b class="field" [style]="'width: 200px'" aria-label="By" [value]="by()" (input)="by.set(b.value)" />
      <h2 [style]="'margin: 28px 0 10px'">How long</h2>
      <v-choice name="How long" [of]="[[false, 'until it is cleaned away', 'you are asked before anything goes'], [true, 'for good', 'for the end of a month or a year, for the tax office']]" [(value)]="good" />
      <ng-template vSide="What goes into it">
        <section class="part"><v-kv [of]="what()" /></section>
        <section class="part"><h3>Room</h3><v-kv [of]="[['A full copy', bytes()]]" /><p class="small">Only what is different is written. It opens as quickly as the others.</p></section>
        <section class="part"><v-tick [(value)]="full" note="For a version that you want to carry away as one file.">write a full copy</v-tick></section>
      </ng-template>
      <v-ver-going [f]="f" />
    </div>
    <div class="foot"><span class="said">{{ f.sort === 'database' || f.sort === 'dataset' ? 'Unique values, links and other rules are tested first' : 'Everything is read once more while it is kept' }}</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!name().trim() || busy() || !f.status()?.changed" (click)="keep()">Keep</button></div>
  `,
})
export class KeepNow {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly name = signal('');
  protected readonly note = signal('');
  protected readonly by = linkedSignal(() => this.f().me());
  protected readonly good = signal(false);
  protected readonly full = signal(false);
  protected readonly busy = signal(false);
  protected readonly some: readonly string[] = (() => {
    const d = new Date();
    return [`Week ${week(d)}`, `End of ${MONTHS[d.getMonth()]}`, `End of ${d.getFullYear()}`, 'Before a change'];
  })();
  protected readonly bytes = computed(() => size(this.f().newest()?.bytes ?? 0));
  private readonly files = resource({ params: () => (this.f().files && this.f().newest() ? this.f().newest()!.version : undefined), loader: ({ params: v }) => this.f().between(v, NOW) });
  protected readonly what = computed<readonly (readonly [string, string])[]>(() => {
    if (this.f().one) {
      const c = this.files.value()?.[0];
      return [['Size', size(c?.now?.size ?? this.f().newest()?.bytes ?? 0)], ...(c?.was ? [['Before', size(c.was.size)] as const] : []), ['What is different', this.f().status()?.changed ? 'its content' : 'nothing']];
    }
    if (this.f().files) {
      const l = this.files.value() ?? [];
      const n = (w: string): string => count(l.filter((c) => c.what === w).length);
      return [['New files', n('new')], ['Changed', n('changed')], ['Gone', n('gone')], ...(this.f().sort === 'fs' ? [['Rights', n('rights')] as const] : [])];
    }
    const d = did(this.f().status()?.tables ?? []);
    return [['New rows', count(d.in)], ['Changed values', count(d.cells)], ['Gone', count(d.out)], ['Structure', d.shape]];
  });
  constructor() {
    effect(() => this.f().wrong.set(''));
    effect(() => this.f().use.status.set(this.f().status()?.changed ? `A new ${this.f().word} will be made` : `Nothing has changed since ${this.f().called(this.f().newest()?.version ?? 0)}`));
  }
  protected async keep(): Promise<void> {
    const f = this.f();
    if (!this.name().trim() || this.busy()) return;
    this.busy.set(true);
    const r = await f.long<{ version: number; changed: boolean }>(`Keep ${f.name}`, { do: 'commit', note: [this.name().trim(), this.note().trim()].filter(Boolean).join('\n'), author: this.by().trim(), complete: this.full() });
    if (r && this.good() && r.changed) await this.shell.try(() => f.ask({ do: 'keep', version: r.version, on: true }));
    this.busy.set(false);
    if (!r) return;
    await f.again();
    void f.use.look();
    this.shell.say(r.changed ? `"${this.name().trim()}" is kept` : `Nothing has changed, so no new ${f.word} was made`);
    this.close();
    f.all();
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
}

/** Everything becomes as it was, after what is there now was kept. */
@Component({
  selector: 'v-ver-bring',
  imports: [Going, Win, Icon, Kv],
  template: `
    <v-win [title]="'Bring ' + f().called(v().version) + ' back?'" [width]="600" (closed)="shell.shut()">
      <p>{{ f().name }} becomes again as it was on {{ day(v().time) }}.</p>
      <div class="box pad pale gap"><v-kv [of]="what.value() ?? [['Counting ..', '']]" /></div>
      <div class="line gap"><v-icon name="tick" class="grn" /><span>{{ f().gone() || f().broken() ? 'All versions stay as they are.' : 'What is there now is kept first, as "Before ' + f().called(v().version) + ' came back".' }}</span></div>
      <div class="line"><v-icon name="tick" class="grn" /><span>No {{ f().word }} is lost. You can come back at any time.</span></div>
      @if (f().sort !== 'archive' && !f().one) {
        <div class="line gap"><span>Do you need only {{ f().sort === 'fs' ? 'a folder' : 'some rows' }}?</span><button type="button" class="link" (click)="shell.shut(); f().back(v().version)">Get {{ f().sort === 'fs' ? 'it' : 'rows' }} from it instead</button></div>
      }
      <v-ver-going [f]="f()" />
      <ng-container foot><button type="button" class="btn" [disabled]="busy()" (click)="shell.shut()">Cancel</button><button type="button" class="btn main" [disabled]="busy()" (click)="go()">{{ f().wrong() ? 'Try again' : 'Bring it back' }}</button></ng-container>
    </v-win>
  `,
})
export class BringWhole {
  protected readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  readonly v = input.required<Version>();
  protected readonly busy = signal(false);
  constructor() {
    effect(() => this.f().wrong.set('')); // that of an earlier try
  }
  protected readonly day = day;
  protected readonly what = resource({
    params: () => ({ f: this.f(), v: this.v() }),
    loader: async ({ params: { f, v } }): Promise<readonly (readonly [string, string])[]> => {
      // what cannot be read cannot be counted either: everything comes from the version
      if (f.gone()) return [['Now', `${f.name} is not there`], ['Comes back', size(v.bytes)]];
      if (f.broken()) return [['Now', 'damaged. It is put aside, beside the whole one'], ['Comes back', size(v.bytes)]];
      if (f.one) {
        const [[now], [then]] = await Promise.all([f.names(NOW).catch(() => []), f.names(v.version)]);
        return [['Size now', now ? size(now.size) : 'the file is gone'], ['Size then', size(then!.size)]];
      }
      if (f.files) {
        const l = await f.between(NOW, v.version);
        const n = (w: string): string => plural(l.filter((c) => c.what === w).length, 'file');
        return [['Come back', n('new')], ['Become as before', n('changed')], ['Go', n('gone')]];
      }
      const t = (await f.compare(v.version, NOW)).details?.tables ?? [];
      return [['Rows that go', count(sum(t.map((x) => x.rows_in)))], ['Rows that come back', count(sum(t.map((x) => x.rows_out)))], ['Values as they were before', count(sum(t.map((x) => x.cells)))]];
    },
  });
  protected async go(): Promise<void> {
    this.busy.set(true);
    const f = this.f();
    const ok = await f.long<{ aside?: string } | null>(`${f.name} comes back`, { do: 'bring', version: this.v().version, was: `Before ${f.called(this.v().version)} came back`, note: `${f.called(this.v().version)} came back`, author: f.me() });
    this.busy.set(false);
    if (ok === undefined) return;
    this.shell.shut(ok ?? {});
  }
}
