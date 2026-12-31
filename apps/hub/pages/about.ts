import { Component, computed, effect, inject, input, resource } from '@angular/core';
import { copyText, day, plural, said } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { RowOf, Rows } from '../../../packages/common/ui/parts';
import { Place, nameOf } from '../../../packages/common/wire/link';
import type { HomeUse } from '../home';
import { FileLog } from './log';
import { Known, SIGN, What, changedWords } from '../state';

/** One file, and everything that has to do with it (`places about`). */
export interface About {
  readonly file: Known;
  readonly in: readonly { readonly name: string; readonly value: string; readonly use: 'database' | 'dataset' | 'archive' | 'explorer' }[];
  readonly checked: { readonly time: number; readonly whole: boolean } | null;
  readonly newest: { readonly note: string; readonly time: number } | null;
  readonly trials: readonly { readonly name: string; readonly by: string }[];
  readonly copies: readonly (Place & { readonly what: What; readonly where: string; readonly same: boolean; readonly time: number; readonly far?: string })[];
  readonly used: readonly (Place & { readonly what: What; readonly name: string; readonly where: string; readonly note: string })[];
  readonly rights: readonly { readonly where: string; readonly may: string; readonly many: boolean; readonly folder?: number }[];
}

@Component({
  selector: 'h-about',
  imports: [FileLog, Rows],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>{{ name() }}</h1><span class="mut">one file, and everything that has to do with it</span></div>
      @if (a.value(); as x) {
        <div class="two">
          <section class="block"><h2>In the file</h2><v-rows [of]="inside()" [key]="150" /></section>
          <section class="block"><h2>Its versions</h2><v-rows [of]="versions()" [key]="150" /></section>
          <section class="block"><h2>Where it is also kept</h2>@if (copies().length) {<v-rows [of]="copies()" [key]="150" />} @else {<p class="mut">Nowhere in your places.</p>}</section>
          <section class="block"><h2>Who uses its data</h2>@if (used().length) {<v-rows [of]="used()" [key]="150" />} @else {<p class="mut">No file in your places says so.</p>}</section>
          <section class="block"><h2>Who may do what</h2><v-rows [of]="rights()" [key]="150" /></section>
          <section class="block"><h2>Go on with it</h2>
            <button type="button" class="link" [style]="'display: block; min-height: 30px'" (click)="u().keep(at())">Keep as a version ..</button>
            <button type="button" class="link" [style]="'display: block; min-height: 30px'" (click)="u().joint.intoArchive([at()])">Put into an archive ..</button>
            @if (x.file.what === 'dataset' || x.file.what === 'import') {
              <button type="button" class="link" [style]="'display: block; min-height: 30px'" (click)="u().joint.intoDatabase(at())">Bring its rows into a database ..</button>
            }
            <button type="button" class="link" [style]="'display: block; min-height: 30px'" (click)="u().joint.intoFiles([at()])">Put into a file system, with rights ..</button>
          </section>
        </div>
        @if (own()) {
          <h-log [u]="u()" [at]="at()" />
        }
      } @else {
        <div class="wait">{{ a.error() ? 'It could not be looked at.' : 'Looking ..' }}</div>
      }
    </div>
    <div class="foot"><span class="said">Copies are compared by their bytes. Nothing is changed by looking</span><button type="button" class="btn" (click)="u().joint.typeAt('vcol stat ' + u().hub.arg(at()), at())">Open in the terminal</button><button type="button" class="btn main" [disabled]="!own() && a.value()?.file?.what !== 'other'" (click)="u().joint.open(at())">Open</button></div>
  `,
})
export class AboutPage {
  private readonly shell = inject(Shell);
  readonly u = input.required<HomeUse>();
  readonly at = input.required<Place>();
  protected readonly name = computed(() => nameOf(this.at().path));
  protected readonly a = resource({ params: () => this.at(), loader: ({ params: at, abortSignal }) => this.u().hub.ask<About>({ do: 'about' }, at, abortSignal) });
  /** What it is known by, whatever it is called: not asked for files that are none of Vcol. */
  private readonly id = resource({
    params: () => (this.own() ? this.at() : undefined),
    loader: ({ params: at, abortSignal }) => this.u().link.use<{ readonly uid?: string | null }>('identity', at, { do: 'show' }, { stop: abortSignal }),
  });
  protected readonly own = computed(() => (this.a.hasValue() ? this.u().joint.own(this.a.value().file) : null));
  constructor() {
    effect(() => {
      const e = this.a.error();
      if (e) this.shell.fail(e);
    });
  }
  private readonly x = computed(() => (this.a.hasValue() ? this.a.value() : null));
  private readonly words = { database: 'Database', dataset: 'Dataset', archive: 'Archive', explorer: 'Files' } as const;
  protected readonly inside = computed<readonly RowOf[]>(() => {
    const x = this.x();
    if (!x) return [];
    const c = x.checked;
    return [
      ...x.in.map((r) => ({ icon: SIGN[x.file.what], name: r.name, value: r.value, note: this.words[r.use], go: true, run: () => this.u().joint.openIn(r.use, this.at()) })),
      { icon: c && !c.whole ? 'warn' : 'check', look: c && !c.whole ? 'amb' : '', name: 'Checked', value: c ? `${said(c.time)}, ${c.whole ? 'whole' : 'damaged'}` : 'not yet', go: true, run: () => this.u().checks() },
      ...this.known(),
    ];
  });
  private known(): readonly RowOf[] {
    if (!this.id.hasValue()) return [];
    const uid = this.id.value().uid;
    if (!uid) return [{ icon: 'doc', name: 'Its ID', value: 'none yet', note: 'it gets one when it is written anew' }];
    return [{ icon: 'doc', name: 'Its ID', value: `${uid.slice(0, 16)} ..`, note: 'copy', go: true, run: () => copyText(uid).then(() => this.u().status.set('The ID is copied, all of it'), (e: unknown) => this.shell.fail(e)) }];
  }
  protected readonly versions = computed<readonly RowOf[]>(() => {
    const x = this.x();
    if (!x) return [];
    const show = (): unknown => this.u().joint.withVersions(this.at());
    return [
      { icon: 'keepit', name: 'Newest', value: x.newest?.note ?? 'none is kept yet', note: x.newest ? day(x.newest.time) : '', go: true, run: x.newest ? show : () => this.u().keep(this.at()) },
      ...(x.file.changed ? [{ icon: 'edit' as const, name: 'Not kept', value: changedWords(x.file), go: true, run: () => this.u().compare(this.at()) }] : []),
      ...x.trials.map((t) => ({ icon: 'trial' as const, name: 'Trial copy', value: t.name, note: t.by, go: true, run: show })),
    ];
  });
  protected readonly copies = computed<readonly RowOf[]>(() => (this.x()?.copies ?? []).map((c) => ({ icon: c.far ? 'server' : SIGN[c.what], name: c.far ?? nameOf(c.path), value: c.where, note: c.same ? 'the same' : `as on ${day(c.time)}`, go: true, run: () => (c.far ? this.u().serverPage(c.folder) : this.u().joint.open(c)) })));
  protected readonly used = computed<readonly RowOf[]>(() => (this.x()?.used ?? []).map((c) => ({ icon: SIGN[c.what], name: c.name, value: c.where, note: c.note, go: true, run: () => this.u().joint.open(c) })));
  protected readonly rights = computed<readonly RowOf[]>(() => (this.x()?.rights ?? []).map((r) => ({ icon: r.many ? 'people' : 'person', name: r.where, value: r.may, go: true, run: () => this.u().people() })));
  protected readonly plural = plural;
}
