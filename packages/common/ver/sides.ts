import { Component, computed, inject, input, linkedSignal, resource } from '@angular/core';
import { copyText, count, day, moment, size } from '../data';
import { Shell } from '../frame/shell';
import { textOf } from '../notes/notes';
import { NotePart } from '../notes/part';
import { Icon } from '../ui/icon';
import { Choice, Kv, Meter } from '../ui/parts';
import { aboveOf } from '../wire/link';
import { did, tableName } from './family';
import type { VersionsPlace } from './place';

/** Beside the list: the version that is chosen, or what is not kept yet. */
@Component({
  selector: 'v-ver-list-side',
  imports: [Kv, Icon, NotePart],
  template: `
    @let f = this.f();
    @if (f.chosen(); as v) {
      <section class="part"><p class="mut">{{ moment(v.time) }}{{ v.author ? ', by ' + v.author : '' }}</p><v-kv [of]="facts()" /></section>
      @if (note()) {
        <section class="part"><h3>Note</h3><p class="lines">{{ note() }}</p></section>
      }
      <v-note-part [notes]="f.notes" kind="version" [key]="'' + v.version" [called]="f.called(v.version)" [title]="false" [may]="true" (word)="f.withWord($event)" />
      @if (v.parent !== null) {
        <section class="part"><h3>Compared with the one before</h3>
          @if (f.files) {
            <v-kv [of]="f.one ? sizes() : (files.value() ?? [['Comparing ..', '']])" />
          } @else {
            @for (c of v.changes; track c.table) {
              <v-kv [of]="[[name(c), told(c)]]" />
            } @empty {
              <p class="small">The rows are the same.</p>
            }
          }
          <button type="button" class="link" (click)="f.whatChanged(v)">Show what changed</button>
        </section>
      }
      @if (v.keep) {
        <section class="part"><h3>Kept for good</h3><div class="line"><v-icon name="lock" /><span class="small">Cleaning never takes it.</span></div></section>
      }
      <section class="part"><button type="button" class="btn" (click)="f.bring(v)">Go back to this {{ f.word }} ..</button></section>
      @if (!f.one) {
      <section class="part"><h3>Name for other programs</h3><p class="mono cut">{{ f.label(v) }}</p><p class="small">A report that reads this name gets the same numbers every time.</p><button type="button" class="link" (click)="f.copyName(v)">Copy the name</button><button type="button" class="link" (click)="f.rename(v)">Another name ..</button></section>
      }
      @if (f.sort === 'database') {
        <section class="part"><h3>Programs in the database</h3><p class="small">They are kept apart from the data. A version does not hold them.</p></section>
      }
    } @else {
      <section class="part">
        <h3>{{ f.looking() ? 'Looking ..' : f.gone() ? f.name + ' is not there any more' : f.broken() ? f.name + ' is damaged' : f.status()?.changed ? 'Not kept yet' : 'Everything is kept' }}</h3>
        @if (f.looking()) {
          <p class="small">whether something has changed since.</p>
        } @else if (f.gone()) {
          <p class="small">It was deleted, moved or renamed. Its versions are still here: choose one and go back to it.</p>
        } @else if (f.broken()) {
          <p class="small">It cannot be read: {{ f.broken() }}. Its versions are still here: choose one and go back to it.</p>
        } @else if (f.status()?.changed) {
          <v-kv [of]="open()" />
          @if (f.one) {
            <button type="button" class="btn main" (click)="f.keepNow()">Keep now ..</button>
            <button type="button" class="link" (click)="f.compareWith(f.newest()!.version)">What is different?</button>
          } @else {
            <button type="button" class="btn main" (click)="f.show('unkept', 'Not kept yet')">Look and keep</button>
          }
        } @else {
          <p class="small">Nothing has changed since {{ f.called(f.newest()?.version ?? 0) }}.</p>
        }
      </section>
      <v-note-part [notes]="f.notes" kind="versions" key="versions" [called]="'all ' + f.word + 's of ' + f.name" [words]="false" [may]="true" />
      @if (f.aside().length) {
        <section class="part"><h3>Put aside</h3><p class="small">{{ f.aside().length === 1 ? 'Changes that wait' : f.aside().length + ' times changes that wait' }} until you bring them back.</p><button type="button" class="link" (click)="f.show('unkept', 'Not kept yet')">Look at them ..</button></section>
      }
      @if (f.status()?.merge) {
        <section class="part"><h3 class="amb">To decide</h3><p class="small">A trial copy is being taken over and waits for you.</p><button type="button" class="btn" (click)="f.show('over', 'To decide', { branch: f.status()!.branch })">Go on</button></section>
      }
      @for (t of f.copies(); track t.name) {
        <section class="part"><h3>Trial copy</h3><b>{{ t.name }}</b>
          @if (titleOf(t.index); as x) {
            <p>{{ x }}</p>
          }
          <p class="small">Begun {{ day(t.made) }}. The original is not touched by it.</p><button type="button" class="link" (click)="f.show('numbers', t.name, { trial: t.name })">Compare with the original ..</button></section>
      }
    }
  `,
})
export class ListSide {
  readonly f = input.required<VersionsPlace>();
  protected readonly titleOf = (index: number): string => textOf(this.f().notes?.find('branch', String(index)), 'title');
  protected readonly moment = moment;
  protected readonly day = day;
  protected readonly name = tableName;
  protected readonly note = computed(() => this.f().chosen()?.note.split('\n').slice(1).join('\n').trim() ?? '');
  protected readonly told = (c: Parameters<typeof did>[0][number]): string => (c.new ? 'new' : c.gone ? 'gone' : [c.rows_in ? `+${count(c.rows_in)}` : '', c.rows_out ? `-${count(c.rows_out)}` : '', c.cells ? `${count(c.cells)} changed` : ''].filter(Boolean).join(', ') || 'structure');
  protected readonly sizes = computed<readonly (readonly [string, string])[]>(() => {
    const v = this.f().chosen();
    const was = this.f().find(v?.parent ?? 0);
    return v && was ? [['Size before', size(was.bytes)], ['Size', size(v.bytes)]] : [['The one before', 'is not there any more']];
  });
  protected readonly facts = computed<readonly (readonly [string, string])[]>(() => {
    const v = this.f().chosen()!;
    return this.f().files ? [['Size', size(v.bytes)], ['Takes', size(v.file_bytes)]] : [['Rows', count(v.rows)], ['Tables', count(v.tables)], ['Columns', count(v.columns)], ['Takes', size(v.file_bytes)]];
  });
  protected readonly files = resource({
    params: () => {
      const v = this.f().chosen();
      return this.f().files && !this.f().one && v?.parent != null ? v : undefined;
    },
    loader: async ({ params: v }): Promise<readonly (readonly [string, string])[]> => {
      const l = await this.f().between(v.parent!, v.version);
      const n = (w: string): string => count(l.filter((c) => c.what === w).length);
      return [['New', n('new')], [this.f().sort === 'fs' ? 'Changed' : 'Replaced', n('changed')], [this.f().sort === 'fs' ? 'Deleted' : 'Taken out', n('gone')], ...(this.f().sort === 'fs' ? [['Rights changed', n('rights')] as const] : [])];
    },
  });
  protected readonly open = computed<readonly (readonly [string, string])[]>(() => {
    if (this.f().files) return [];
    const d = did(this.f().status()?.tables ?? []);
    return [['Changed values', count(d.cells)], ['New rows', count(d.in)], ['Gone', count(d.out)]];
  });
}

@Component({
  selector: 'v-ver-compare-side',
  imports: [Meter, Kv],
  template: `
    @if (f().files) {
      <section class="part">
        @for (k of folders.value() ?? []; track k[0]) {
          <div [style]="'display: grid; grid-template-columns: 100px 1fr 40px; gap: 8px; align-items: center; min-height: 32px'"><span class="cut">{{ k[0] || 'first folder' }}</span><v-meter [name]="k[0]" [part]="k[1]" [all]="top()" /><span class="num" [style]="'text-align: right'">{{ count(k[1]) }}</span></div>
        } @empty {
          <p class="mut">{{ folders.isLoading() ? 'Counting ..' : 'Nothing is different.' }}</p>
        }
      </section>
    } @else {
      @for (t of tables.value() ?? []; track t.table) {
        <section class="part"><h3>{{ name(t) }}</h3><v-kv [of]="[['New rows', count(t.rows_in)], ['Changed values', count(t.cells)], ['Gone', count(t.rows_out)]]" /></section>
      }
      @if (to()) {
        <section class="part"><h3>Take them back</h3><p class="small">Only what this version changed gets its old values again. All that came later stays.</p><button type="button" class="btn" [disabled]="f().find(to())?.parent !== from()" (click)="f().undo(f().find(to())!)">Take back ..</button></section>
      }
    }
  `,
})
export class CompareSide {
  readonly f = input.required<VersionsPlace>();
  readonly from = input.required<number>();
  readonly to = input.required<number>();
  protected readonly count = count;
  protected readonly name = tableName;
  protected readonly folders = resource({
    params: () => (this.f().files ? { a: this.from(), b: this.to() } : undefined),
    loader: async ({ params: p }) => {
      const by = new Map<string, number>();
      for (const c of await this.f().between(p.a, p.b)) {
        const k = aboveOf(c.path).split('/').filter(Boolean)[0] ?? '';
        by.set(k, (by.get(k) ?? 0) + 1);
      }
      return [...by].sort((x, y) => y[1] - x[1]).slice(0, 20);
    },
  });
  protected readonly top = computed(() => this.folders.value()?.[0]?.[1] ?? 1);
  protected readonly tables = resource({ params: () => (this.f().files ? undefined : { a: this.from(), b: this.to() }), loader: async ({ params: p }) => (await this.f().compare(p.a, p.b)).details?.tables ?? [] });
}

@Component({
  selector: 'v-ver-trial-side',
  imports: [Kv, Choice, NotePart],
  template: `
    @if (it(); as t) {
      <section class="part"><v-kv [of]="[['Begun', day(t.made)], ['Versions in it', '' + t.forward], ['Newer in the original', '' + t.backward]]" /></section>
      <v-note-part [notes]="f().notes" kind="branch" [key]="'' + t.index" [called]="t.name" [words]="false" [may]="true" />
      <section class="part"><h3>Who may change it</h3><v-choice name="Who may change it" [of]="[[false, 'whoever may change ' + f().name], [true, 'nobody, it is finished']]" [value]="closed()" (valueChange)="close(t.name, $event)" /></section>
      <section class="part">
        <button type="button" class="link" (click)="f().openTrial(t.name)">Open it</button>
        <button type="button" class="link" (click)="f().show('over', 'Take over', { trial: t.name })">Take it over into the original ..</button>
        <button type="button" class="link" (click)="f().pull(t.name)">Bring it up to date ..</button>
        <button type="button" class="link" (click)="f().moveUp(t.name)">Let it begin from the original of now ..</button>
        <button type="button" class="link" (click)="f().setBack(t.name)">Set it back ..</button>
        <button type="button" class="link" [disabled]="t.open" (click)="f().standard(t.name)">{{ t.open ? 'Programs take it when they name no copy' : 'Take it when no copy is named' }}</button>
        @if (t.open) {
          <button type="button" class="link" (click)="f().standard(f().main())">Take the original again</button>
        }
        <button type="button" class="link" (click)="f().lock(t.name, !t.protected)">{{ t.protected ? 'Unlock it' : 'Lock it: changes only by taking over' }}</button>
        <button type="button" class="link" (click)="f().renameTrial(t.name)">Rename ..</button>
        <button type="button" class="link amb" (click)="f().dropTrial(t.name)">Throw it away ..</button>
      </section>
    }
  `,
})
export class TrialSide {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly day = day;
  protected readonly it = computed(() => this.f().trials().find((t) => t.name === this.f().trial()));
  protected readonly closed = linkedSignal(() => this.it()?.closed ?? false);
  protected async close(name: string, on: boolean): Promise<void> {
    this.closed.set(on);
    await this.shell.try(() => this.f().ask({ do: on ? 'close' : 'reopen', name }));
    await this.f().again();
  }
}

@Component({
  selector: 'v-ver-good-side',
  imports: [Kv],
  template: `
    @if (f().chosen(); as v) {
      <section class="part"><h3>Used by its name</h3><p class="small">Programs and reports can ask for {{ f().label(v) }}. If you change that name, they no longer find it.</p><button type="button" class="link" (click)="f().rename(v)">Another name ..</button></section>
      <section class="part"><h3>Proof</h3><v-kv [of]="[['Rows', count(v.rows)], ['Size', size(v.bytes)]]" /><button type="button" class="link" (click)="proof()">Copy a proof as a text</button><p class="small">Checksum, date and number of rows, to be put with the papers.</p></section>
    }
  `,
})
export class GoodSide {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly count = count;
  protected readonly size = size;
  protected async proof(): Promise<void> {
    const f = this.f();
    const v = f.chosen()!;
    const r = await this.shell.try(() => f.ask<{ sha256: string; bad: number }>({ do: 'proof', version: v.version }));
    if (!r) return;
    if (r.bad) return this.shell.say('It is not whole. There is no proof for it');
    await copyText([`File: ${f.name}`, `Version: ${f.called(v.version)} (${v.version})`, `Kept: ${moment(v.time)}${v.author ? `, by ${v.author}` : ''}`, `Rows: ${v.rows}`, `Bytes: ${v.bytes}`, `SHA-256 of the whole file: ${r.sha256}`, `Checked: ${moment(Date.now())}, whole`].join('\n'));
    this.shell.say('The proof is copied');
  }
}

@Component({
  selector: 'v-ver-join-side',
  imports: [Icon],
  template: `
    <section class="part"><p class="small">You can no longer go to a single one of them, or see who changed a value in which.</p></section>
    <section class="part"><h3>Until when it can be undone</h3><p class="small">They stay in the room of cleaning for 30 days. Then the next cleaning takes them.</p></section>
    @if (f().copies().length) {
      <section class="part"><h3>What stands in the way</h3>
        @for (t of f().copies(); track t.name) {
          <div class="line"><v-icon name="warn" class="amb" /><b>{{ t.name }} began at {{ t.stands === null ? 'the first' : f().called(t.stands) }}</b></div>
        }
        <p class="small">A trial copy keeps the versions it needs. They go when it is gone.</p>
      </section>
    }
  `,
})
export class JoinSide {
  readonly f = input.required<VersionsPlace>();
}

@Component({
  selector: 'v-ver-room-side',
  template: `
    <section class="part"><p class="small">A version is kept as what is different from the one before. After some of them a full copy is made, so it always opens quickly.</p></section>
    <section class="part"><h3>A full copy after, in a row</h3><input #d class="field" type="number" min="1" max="1000" aria-label="In a row" [value]="limits.value()?.most_diffs ?? 16" /><h3>or above this share, in %</h3><input #p class="field" type="number" min="1" max="1000" aria-label="Share" [value]="limits.value()?.most_percent ?? 50" /><button type="button" class="btn" (click)="set(+d.value, +p.value)">Take these</button><p class="small gap">Smaller numbers: opens quicker. Larger numbers: takes less room.</p></section>
    <section class="part"><h3>Moving a file</h3><p class="small">The versions of {{ f().name }} lie beside it, in {{ folder() }}. Move them together, or use "Move" in Vcol.</p></section>
  `,
})
export class RoomSide {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly folder = computed(() => (this.f().one ? `${this.f().name}.kept` : `${this.f().name.replace(/\.vcol$/, '')}.versions`));
  protected readonly limits = resource({ params: () => this.f(), loader: ({ params: f }) => f.ask<{ most_diffs: number; most_percent: number }>({ do: 'limits' }) });
  protected async set(most_diffs: number, most_percent: number): Promise<void> {
    if ((await this.shell.try(() => this.f().ask({ do: 'limits', most_diffs, most_percent }).then(() => true))) === undefined) return;
    this.limits.reload();
    this.shell.say('It counts from the next version on');
  }
}
