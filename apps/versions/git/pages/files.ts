import { Component, computed, effect, input, linkedSignal, resource, signal } from '@angular/core';
import { count, day, moment, plural, size } from '../../../../packages/common/data';
import { iconOf } from '../../../../packages/common/ui/icon-of';
import { Col, List } from '../../../../packages/common/ui/list';
import { Kv, Path, Pick, Seg } from '../../../../packages/common/ui/parts';
import { Source } from '../../../../packages/common/view/source';
import { aboveOf, nameOf } from '../../../../packages/common/wire/link';
import { words } from '../diff';
import { Answered, Commit, diffOf, short } from '../model';
import { Diff } from '../diff';
import { GitPage, GitSide, both } from './base';

interface Row {
  readonly name: string;
  readonly path: string;
  readonly kind: 'folder' | 'file' | 'run' | 'link' | 'module';
  readonly size: number | null;
}
const chosen = signal<Row | null>(null);
const last = signal<ReadonlyMap<string, Commit>>(new Map());

/** The files of a branch or of any commit. */
@Component({
  selector: 'g-files',
  imports: [List, Pick, Path],
  template: `
    <div class="body">
      <div class="head"><h1>Files</h1><span class="mut">{{ at() ? 'as they were in ' + short(at()) : 'as they are in the branch' }}</span><span class="end" [style]="'margin-left: auto'">@if (!at()) {<span class="mut">Branch</span><v-pick name="Branch" [of]="branches()" [value]="c().branch()" (valueChange)="c().branch.set($event)" />}</span></div>
      @if (folder()) {
        <div [style]="'margin-bottom: 14px'"><v-path [of]="path()" (went)="up($event)" /></div>
      }
      <v-list [whole]="true" name="Files" [height]="42" [rows]="all.value() ?? []" [cols]="cols()" [icon]="icon" [chosen]="picked()" (chosenChange)="pick($event)" [none]="all.isLoading() ? 'Reading ..' : 'Nothing is in it.'" (opened)="open($event)" />
      @if (all.error(); as e) {
        <p class="amb gap">{{ e.message }}</p>
      }
      <p class="small gap">This is the state of {{ short(at() || c().tip(c().branch())) }}. What lies in the work folder and is not saved yet is under Changes.</p>
    </div>
    @if (one(); as r) {
      <div class="foot"><span class="said">{{ r.name }} is chosen</span>
        @if (r.kind !== 'folder') {
          <button type="button" class="btn" (click)="u().file(r.path, ref(), true)">Who wrote it</button>
          @if (!at()) {
            <button type="button" class="btn" (click)="u().write(r.path, c().branch())">Change ..</button>
          }
        }
        <button type="button" class="btn main" (click)="open(r)">Open</button>
      </div>
    }
  `,
})
export class Files extends GitPage {
  readonly at = input('');
  protected readonly short = short;
  protected readonly ref = computed(() => this.at() || this.c().branch());
  protected readonly folder = linkedSignal({ source: this.ref, computation: () => '' });
  protected readonly path = computed(() => [this.c().name, ...this.folder().split('/')]);
  protected readonly branches = computed(() => (this.c().info()?.branches ?? []).map((b) => [b.name, b.name] as const));
  protected readonly all = resource({
    params: () => ({ at: this.ref(), path: this.folder(), i: this.c().info() }),
    loader: async ({ params: p }) => {
      const l = await this.c().ask<readonly Omit<Row, 'path'>[]>({ do: 'files', at: p.at, ...(p.path ? { path: p.path } : {}) });
      const rows = l.map((e): Row => ({ ...e, path: p.path ? `${p.path}/${e.name}` : e.name }));
      rows.sort((a, b) => Number(b.kind === 'folder') - Number(a.kind === 'folder'));
      last.set(new Map());
      // who changed each last comes after the names
      void (async () => {
        for (let k = 0; k < rows.length; k += 6) {
          const got = await Promise.all(rows.slice(k, k + 6).map((r) => this.c().ask<readonly Commit[]>({ do: 'log', at: p.at, path: r.path, most: 1 }).then((x) => [r.path, x[0]] as const, () => [r.path, undefined] as const)));
          if (this.ref() !== p.at || this.folder() !== p.path) return;
          last.update((m) => new Map([...m, ...got.filter((g): g is readonly [string, Commit] => !!g[1])]));
        }
      })();
      return rows;
    },
  });
  protected readonly one = computed(() => ((this.all.hasValue() ? this.all.value() : []).includes(chosen()!) ? chosen() : null));
  protected readonly picked = computed<ReadonlySet<Row>>(() => new Set(this.one() ? [this.one()!] : []));
  protected readonly icon = (r: Row) => (r.kind === 'folder' ? ('folder' as const) : r.kind === 'link' || r.kind === 'module' ? ('link' as const) : iconOf(r.name));
  protected readonly cols = computed<readonly Col<Row>[]>(() => {
    const l = last();
    return [
      { title: 'Name', text: (r) => r.name },
      { title: 'Changed last by', grow: 2, text: (r) => l.get(r.path)?.title ?? '' },
      { title: 'Who', width: 110, look: 'mut', text: (r) => l.get(r.path)?.name ?? '' },
      { title: 'When', width: 120, look: 'mut', text: (r) => day(l.get(r.path)?.ms ?? 0) },
    ];
  });
  constructor() {
    super();
    effect(() => this.u().status.set(`${this.at() ? short(this.at()) : this.c().branch()}, ${plural(this.c().files(), 'file')}`));
  }
  protected pick(s: ReadonlySet<Row>): void {
    chosen.set([...s][0] ?? null);
  }
  protected up(k: number): void {
    this.folder.set(this.folder().split('/').slice(0, k).join('/'));
  }
  protected open(r: Row): void {
    if (r.kind === 'folder') this.folder.set(r.path);
    else if (r.kind === 'module') this.shell.say(`${r.name} is a submodule: only its name is kept`);
    else this.u().file(r.path, this.ref());
  }
}
@Component({
  selector: 'g-file-side',
  imports: [Kv],
  template: `
    @if (one(); as r) {
      <section class="part"><h3>{{ r.name }}</h3><v-kv [of]="facts()" /></section>
      <section class="part"><h3>Commits of this file</h3>
        @for (x of log.value() ?? []; track x.id) {
          <button type="button" class="line" [style]="'width: 100%; min-height: 27px; margin: 0'" (click)="u().commit(x.id)"><span class="mono" [style]="'width: 64px; color: var(--blu); font-size: 12px'">{{ short(x.id) }}</span><span class="cut">{{ x.title }}</span></button>
        }
      </section>
      <section class="part"><button type="button" class="link" (click)="compare(r)">Compare with another state ..</button><button type="button" class="link" (click)="where(r)">Show the file in Files</button></section>
    } @else {
      <section class="part"><p class="small">Choose a file to see its commits.</p></section>
    }
  `,
})
export class FileSide extends GitSide {
  protected readonly short = short;
  protected readonly one = chosen;
  private readonly at = computed(() => String(this.page().inputs['at'] || this.c().branch()));
  protected readonly log = resource({ params: () => (this.one() ? { path: this.one()!.path, at: this.at() } : undefined), loader: ({ params: p }) => this.c().ask<readonly Commit[]>({ do: 'log', ...p, most: 20 }) });
  private readonly read = resource({ params: () => (this.one() && this.one()!.kind !== 'folder' && (this.one()!.size ?? 0) < 1e6 ? { path: this.one()!.path, at: this.at() } : undefined), loader: ({ params: p }) => this.c().read(p.at, p.path) });
  protected readonly facts = computed(() => {
    const r = this.one()!;
    const t = this.read.hasValue() ? this.read.value()?.text : undefined;
    const n = this.log.hasValue() ? (this.log.value()?.length ?? 0) : 0;
    return [...(t === undefined ? [] : [['Lines', count(t.split('\n').length - (t.endsWith('\n') ? 1 : 0))] as const]), ...(r.size === null || r.kind === 'folder' ? [] : [['Size', size(r.size)] as const]), ['Commits', n >= 20 ? '20 or more' : String(n)] as const];
  });
  protected compare(r: Row): void {
    const l = this.log.value() ?? [];
    this.shell.menu({ clientX: innerWidth - 320, clientY: 300 }, l.slice(1).map((x) => ({ label: x.title, note: short(x.id), icon: 'commit', run: () => this.u().page(`compare:${x.id}:${this.at()}`, 'Compare', this.u().compareView, { from: this.at(), into: x.id, path: r.path }) })));
  }
  protected where(r: Row): void {
    this.shell.say(`${this.c().folder === '/' ? '' : this.c().folder}/${aboveOf(r.path) ? aboveOf(r.path) + '/' : ''}${nameOf(r.path)} in ${this.u().holds}. The app File System shows it there`);
  }
}

interface Blame {
  readonly lines: readonly number[];
  readonly commits: readonly { readonly id: string; readonly name: string; readonly ms: number; readonly title: string }[];
}
/** One file of a commit, and who wrote which line. */
@Component({
  selector: 'g-one-file',
  imports: [Path, Seg],
  template: `
    <div class="view-head"><v-path [of]="ways()" (went)="u().files_(isId() ? at() : '')" /><v-seg name="How to look" [of]="[[false, 'Read'], [true, 'Who wrote it']]" [width]="122" [(value)]="who" /></div>
    <div class="view-main">
      @if (read.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else if (read.value(); as r) {
        @if (r.text === undefined) {
          <p class="mut">It is no text: {{ size(r.size) }}.</p>
        } @else {
          <div class="diff" [style]="'flex: 1; min-height: 0; overflow: auto'">
            @for (l of lines(); track $index) {
              <div class="code-line" [class.marked]="who() && chosen() >= 0 && l.by === chosen()">
                @if (who()) {
                  <button type="button" class="by" [class.first]="l.first" [attr.aria-label]="l.first ? null : 'The same commit as the line above'" [tabIndex]="l.first ? 0 : -1" (click)="chosen.set(l.by)">
                    @if (l.first && l.c; as c) {
                      <span class="mono">{{ short(c.id) }}</span><span class="cut">{{ c.name }}</span><span class="mut">{{ day(c.ms).slice(5) }}</span>
                    }
                  </button>
                }
                <span class="no">{{ $index + 1 }}</span><span class="text">@for (w of words(l.text); track $index) {<span [class]="w.look">{{ w.t }}</span>}</span>
              </div>
            }
          </div>
          @if (who()) {
            <p class="small" [style]="'padding: 12px 0 0'">The marked lines are those of the commit on the right.</p>
          }
        }
      } @else {
        <p class="wait">Reading ..</p>
      }
    </div>
    <div class="foot"><span class="said">{{ foot() }}</span>
      @if (who() && now()) {
        <button type="button" class="btn" [disabled]="!before()" (click)="u().file(path(), before()!, true)">Before that commit</button>
      }
      @if (!isId()) {
        <button type="button" class="btn main" (click)="u().write(path(), at())">Change ..</button>
      }
    </div>
  `,
})
export class OneFile extends GitPage {
  readonly path = input.required<string>();
  readonly at = input.required<string>();
  readonly blame = input(false);
  protected readonly short = short;
  protected readonly size = size;
  protected readonly day = day;
  protected readonly words = words;
  private readonly mine = this.shell.now()!;
  protected readonly chosen = both(this.mine, 'chosen', () => signal(-1));
  private readonly said = both(this.mine, 'commits', () => signal<Blame['commits']>([]));
  protected readonly who = linkedSignal(() => this.blame());
  protected readonly isId = computed(() => /^[0-9a-f]{40}$/.test(this.at()));
  protected readonly ways = computed(() => [this.c().name, ...this.path().split('/')]);
  protected readonly read = resource({ params: () => ({ at: this.at(), path: this.path(), i: this.c().info() }), loader: ({ params: p }) => this.c().read(p.at, p.path) });
  private readonly blames = resource({ params: () => (this.who() && this.read.hasValue() && this.read.value().text !== undefined ? { at: this.at(), path: this.path() } : undefined), loader: ({ params: p }) => this.c().ask<Blame>({ do: 'blame', ...p }) });
  protected readonly lines = computed(() => {
    const t = this.read.value()?.text ?? '';
    const b = this.blames.hasValue() ? this.blames.value() : undefined;
    const all = t.replace(/\n$/, '').split('\n');
    return all.map((text, k) => ({ text, by: b?.lines[k] ?? -1, first: k === 0 || b?.lines[k] !== b?.lines[k - 1], c: b?.commits[b.lines[k]!] ?? null }));
  });
  protected readonly now = computed(() => this.said()[this.chosen()] ?? null);
  protected readonly before = computed(() => this.c().commit(this.now()?.id ?? '-')?.parents[0]);
  protected readonly foot = computed(() => {
    const n = this.now();
    return this.who() && n ? `${plural(this.lines().filter((l) => l.by === this.chosen()).length, 'line')} of commit ${short(n.id)} are marked` : `As in ${this.isId() ? short(this.at()) : this.at()}`;
  });
  constructor() {
    super();
    effect(() => {
      if (!this.blames.hasValue()) return;
      this.said.set(this.blames.value().commits);
      if (this.chosen() < 0) this.chosen.set(this.blames.value().commits.reduce((k, c, n, l) => (c.ms > l[k]!.ms ? n : k), 0));
    });
    effect(() => this.u().status.set(`${nameOf(this.path())}: ${plural(this.lines().length, 'line')}${this.said().length ? `, ${plural(this.said().length, 'commit')}` : ''}`));
  }
}
@Component({
  selector: 'g-one-file-side',
  imports: [Kv],
  template: `
    @if (one(); as x) {
      <section class="part"><h2 [style]="'margin-bottom: 8px'">{{ x.title }}</h2><v-kv [of]="[['Commit', short(x.id)], ['By', x.name], ['When', moment(x.ms)]]" /><p class="lines">{{ whole()?.text }}</p></section>
      <section class="part"><button type="button" class="link" (click)="u().commit(x.id)">Look at the commit</button></section>
    } @else {
      <section class="part"><p class="small">"Who wrote it" shows for each line which commit it came with.</p></section>
    }
  `,
})
export class OneFileSide extends GitSide {
  protected readonly short = short;
  protected readonly moment = moment;
  protected readonly one = computed(() => both(this.page(), 'commits', () => signal<Blame['commits']>([]))()[both(this.page(), 'chosen', () => signal(-1))()] ?? null);
  protected readonly whole = computed(() => this.c().commit(this.one()?.id ?? '-'));
}

/** A file is changed and goes straight into a commit; no work folder is needed for that. */
@Component({
  selector: 'g-write',
  imports: [Path, Seg, Source, Diff],
  template: `
    <div class="view-head"><v-path [of]="ways()" /><v-seg name="How to look" [of]="[[false, 'Write'], [true, 'Changes']]" [width]="122" [(value)]="look" /></div>
    <div class="view-main">
      @if (read.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else if (read.value(); as r) {
        @if (r.text === undefined) {
          <p class="mut">It is no text and cannot be written here.</p>
        } @else if (look()) {
          <div [style]="'flex: 1; min-height: 0; overflow: auto'"><g-diff [of]="diff()" /></div>
        } @else {
          <v-source [style]="'flex: 1'" [name]="path()" [text]="text()" [writes]="true" [wraps]="false" [changed]="lines()" (edited)="text.set($event.now)" />
        }
        <div class="two" [style]="'flex: none; grid-template-columns: 2fr 1fr; margin-top: 14px'"><label><b>What was done</b><input #t class="field" [style]="'width: 100%; margin-top: 6px'" [value]="title()" (input)="title.set(t.value)" /></label><label><b>Save on</b><input #b class="field" [style]="'width: 100%; margin-top: 6px'" [value]="on()" (input)="on.set(b.value)" list="branches" /></label></div>
        <datalist id="branches">@for (x of c().info()?.branches; track x.name) {<option [value]="x.name"></option>}</datalist>
        <p class="small" [style]="'padding-top: 10px'">Written straight into a commit. No work folder is needed for that.{{ isNew() ? ' ' + on() + ' is a new branch.' : '' }}{{ guarded() ? ' ' + on() + ' has a rule: only by a proposal.' : '' }}</p>
      }
    </div>
    <div class="foot"><span class="said">Seen: {{ branch() }}, {{ short(seen()) }}</span><button type="button" class="btn" [disabled]="!changed()" (click)="text.set(read.value()?.text ?? '')">Throw my change away</button><button type="button" class="btn" [disabled]="!ready() || guarded()" (click)="save(false)">Save</button><button type="button" class="btn main" [disabled]="!ready() || on() === c().main()" (click)="save(true)">Save and propose ..</button></div>
  `,
})
export class WriteFile extends GitPage {
  readonly path = input.required<string>();
  readonly branch = input.required<string>();
  protected readonly short = short;
  protected readonly look = signal(false);
  protected readonly busy = signal(false);
  protected readonly title = signal('');
  protected readonly on = linkedSignal(() => (this.c().guarded(this.branch()) ? `${this.u().user() || 'my'}-${nameOf(this.path()).replace(/[^A-Za-z0-9_-]+/g, '-')}` : this.branch()));
  protected readonly seen = signal('');
  protected readonly ways = computed(() => [this.c().name, ...this.path().split('/')]);
  protected readonly read = resource({
    params: () => ({ at: this.branch(), path: this.path() }),
    loader: ({ params: p }) => {
      // what others save meanwhile is put together with it
      this.seen.set(this.c().tip(p.at));
      return this.c().read(this.c().tip(p.at), p.path);
    },
  });
  protected readonly text = linkedSignal(() => (this.read.hasValue() ? (this.read.value().text ?? '') : ''));
  protected readonly changed = computed(() => this.read.hasValue() && this.read.value().text !== undefined && this.text() !== this.read.value().text);
  protected readonly diff = computed(() => diffOf(this.path(), this.read.value()?.text ?? '', this.text()));
  protected readonly lines = computed(() => new Set(this.changed() && this.text().length < 500_000 ? this.diff().lines.filter((l) => l.sign === '+').map((l) => l.b) : []));
  protected readonly isNew = computed(() => !!this.on() && !this.c().tip(this.on()));
  protected readonly guarded = computed(() => this.c().guarded(this.on()) > 0);
  protected readonly ready = computed(() => this.changed() && !!this.title().trim() && !!this.on().trim() && !this.busy());
  constructor() {
    super();
    const p = this.shell.now()!;
    p.leaving = async () => {
      if (!this.changed()) return true;
      const { ask } = await import('../../../../packages/common/ui/ask');
      return (await ask(this.shell, `Leave ${nameOf(this.path())}?`, ['Your change is not saved. It is gone then.'], [['Stay', true], ['Throw it away']])) === 1;
    };
    effect(() => {
      p.mark.set(this.changed());
      this.u().status.set(this.changed() ? `${plural(this.lines().size || 1, 'line')} changed, not saved` : 'Nothing is changed yet');
    });
  }
  protected async save(propose: boolean): Promise<void> {
    this.busy.set(true);
    this.u().status.set('Saving ..');
    const c = this.c();
    const q = { do: 'write', branch: this.on(), seen: this.seen(), changes: [{ path: this.path(), text: this.text() }], text: this.title(), by: { name: this.u().user() } };
    const r = await this.shell.try(async () => {
      if (this.isNew()) await c.ask({ do: 'branch', name: this.on(), at: this.seen() });
      return c.ask<Answered>(q);
    });
    this.busy.set(false);
    const on = this.on();
    if (!(await this.u().done(r, `Saved on ${on}`, { from: 'your change', into: on, again: (solved) => c.ask<Answered>({ ...q, solved }) }))) return;
    this.shut();
    if (propose) this.u().propose(on);
  }
}
