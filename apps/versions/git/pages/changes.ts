import { Component, computed, effect, resource, signal } from '@angular/core';
import { plural } from '../../../../packages/common/data';
import type { Page } from '../../../../packages/common/frame/use';
import { ask } from '../../../../packages/common/ui/ask';
import { iconOf } from '../../../../packages/common/ui/icon-of';
import { Icon } from '../../../../packages/common/ui/icon';
import { Col, List } from '../../../../packages/common/ui/list';
import { Kv } from '../../../../packages/common/ui/parts';
import { Diff } from '../diff';
import { Answered, Changed, diffOf } from '../model';
import { GitPage, GitSide, both } from './base';
import { added } from './commits';

interface Draft {
  readonly title: ReturnType<typeof signal<string>>;
  readonly why: ReturnType<typeof signal<string>>;
  /** '': on the branch of the work folder. */
  readonly on: ReturnType<typeof signal<string>>;
}
const draft = (p: Page): Draft => both(p, 'draft', () => ({ title: signal(''), why: signal(''), on: signal('') }));
const messageOf = (d: Draft): string => `${d.title().trim()}${d.why().trim() ? `\n\n${d.why().trim()}` : ''}`;
const base64 = (b: Uint8Array): string => {
  let s = '';
  for (let k = 0; k < b.length; k += 0x8000) s += String.fromCharCode(...b.subarray(k, k + 0x8000));
  return btoa(s);
};

/** What lies in a work folder and is not saved yet. */
@Component({
  selector: 'g-changes',
  imports: [Icon, Diff],
  template: `
    <div class="body">
      <div class="head"><h1>Changes</h1><span class="mut">in the work folder {{ c().desk() }}, branch {{ branch() }}</span></div>
      <table class="plain">
        <thead><tr><th [style]="'width: 40px'"></th><th>File</th><th [style]="'width: 130px'">What</th><th [style]="'width: 110px; text-align: right'">Lines</th></tr></thead>
        <tbody>
          @for (f of c().changed(); track f.path) {
            <tr [style.background]="one() === f ? 'var(--cho)' : null" (click)="chosen.set(f.path)"><td><input type="checkbox" [attr.aria-label]="'take ' + f.path" [checked]="!left().has(f.path)" (change)="turn(f.path)" (click)="$event.stopPropagation()" /></td><td><v-icon [name]="icon(f.path)" /> {{ f.path }}</td><td class="mut">{{ f.from ? 'was ' + f.from : f.what }}</td><td class="mono" [style]="'text-align: right'">{{ added(f) }}</td></tr>
          } @empty {
            <tr><td></td><td class="mut">Nothing has changed since the last commit.</td><td></td><td></td></tr>
          }
        </tbody>
      </table>
      @if (one(); as f) {
        <div [style]="'margin: 20px 0 8px'"><b>{{ f.path }}</b></div>
        @if (diff.error(); as e) {
          <p class="amb">{{ e.message }}</p>
        } @else if (diff.value(); as d) {
          <g-diff [of]="d" />
          <p class="small gap">{{ places() }}</p>
        }
      }
    </div>
    <div class="foot"><span class="said">{{ foot() }}</span><button type="button" class="btn" [disabled]="!one() || busy()" (click)="away(one()!)">Throw a change away ..</button><button type="button" class="btn main" [disabled]="busy() || !taken().length || !d.title().trim() || closed()" (click)="save()">Save</button></div>
  `,
})
export class Changes extends GitPage {
  private readonly mine = this.shell.now()!;
  protected readonly d = draft(this.mine);
  protected readonly icon = iconOf;
  protected readonly added = added;
  protected readonly busy = signal(false);
  protected readonly chosen = signal('');
  /** Files that wait for another commit. */
  protected readonly left = signal<ReadonlySet<string>>(new Set());
  protected readonly branch = computed(() => this.c().now()?.branch ?? '');
  protected readonly one = computed(() => this.c().changed().find((f) => f.path === this.chosen()) ?? this.c().changed()[0] ?? null);
  protected readonly taken = computed(() => this.c().changed().filter((f) => !this.left().has(f.path)));
  /** The branch lets nobody save straight into it. */
  protected readonly closed = computed(() => !this.d.on() && this.c().guarded(this.branch()) > 0);
  protected readonly diff = resource({
    params: () => (this.one() ? { f: this.one()!, at: this.c().now()?.shows ?? '' } : undefined),
    loader: async ({ params: p }) => {
      const none = { path: p.f.path, lines: [], add: 0, del: 0, bytes: true };
      if (p.f.add === null) return none;
      const [was, now] = await Promise.all([p.f.what === 'new' ? '' : this.c().read(p.at, p.f.from ?? p.f.path).then((r) => r.text ?? null), p.f.what === 'gone' ? '' : this.c().lying(p.f.path)]);
      return was === null || now === null ? none : diffOf(p.f.path, was, now);
    },
  });
  protected readonly places = computed(() => plural((this.diff.hasValue() ? this.diff.value()?.lines ?? [] : []).filter((l) => l.sign === '@').length, 'place'));
  protected readonly foot = computed(() => {
    const all = this.c().changed().length;
    const l = [...this.left()].filter((p) => this.c().changed().some((f) => f.path === p));
    return !all ? '' : `${this.taken().length} of ${plural(all, 'file')} go in${l.length ? `, ${l.length === 1 ? `${l[0]} waits` : `${l.length} wait`}` : ''}${this.closed() ? `. ${this.branch()} has a rule: choose a new branch at the right` : ''}`;
  });
  constructor() {
    super();
    effect(() => {
      this.mine.mark.set(this.c().changed().length > 0);
      this.u().status.set(this.c().changed().length ? `${plural(this.c().changed().length, 'file')} ${this.c().changed().length === 1 ? 'is' : 'are'} not saved yet` : 'Everything is saved');
    });
  }
  protected turn(path: string): void {
    this.left.update((s) => {
      const n = new Set(s);
      if (!n.delete(path)) n.add(path);
      return n;
    });
  }
  protected async away(f: Changed): Promise<void> {
    if ((await ask(this.shell, `Throw the change of ${f.path} away?`, [f.what === 'new' ? 'The file is new. It is deleted from the work folder.' : 'The file becomes as it is in the last commit.', 'It was never saved in a commit, so it cannot be brought back from here.'], [['Leave it'], ['Throw it away', true]])) !== 1) return;
    const c = this.c();
    const fs = (q: { readonly do: string } & Readonly<Record<string, unknown>>, data?: Uint8Array): Promise<unknown> => c.link.use('fs', c.place, q, { data });
    const at = (p: string): string => `${c.desk() === '/' ? '' : c.desk()}/${p}`;
    this.busy.set(true);
    await this.shell.try(async () => {
      if (f.what !== 'gone' && (f.what === 'new' || f.from)) await fs({ do: 'remove', path: at(f.path) });
      if (f.what !== 'new') {
        const r = await c.read(c.now()!.shows, f.from ?? f.path);
        await fs({ do: 'write', path: at(f.from ?? f.path), keep: true }, r.text !== undefined ? new TextEncoder().encode(r.text) : Uint8Array.from(atob(r.base64!), (x) => x.charCodeAt(0)));
      }
    });
    this.busy.set(false);
    await this.u().again();
  }
  protected async save(): Promise<void> {
    const c = this.c();
    const now = c.now()!;
    const by = { name: this.u().user() };
    if (now.behind && !this.d.on()) return this.u().faster();
    this.busy.set(true);
    const on = this.d.on() || now.branch;
    const all = this.taken().length === c.changed().length && !this.d.on();
    let q: { readonly do: string } & Readonly<Record<string, unknown>>;
    const r = await this.shell.try(async () => {
      if (all) q = { do: 'save', desk: c.desk(), text: messageOf(this.d), by };
      else {
        // only some of the files, or another branch: they are written there one by one
        const changes = await Promise.all(this.taken().flatMap((f) => [...(f.from && f.what === 'moved' ? [{ path: f.from, what: 'gone' }] : []), f]).map(async (f) => (f.what === 'gone' ? { path: f.path, drop: true } : { path: f.path, base64: base64(await c.link.useBytes('fs', c.place, { do: 'read', path: `${c.desk() === '/' ? '' : c.desk()}/${f.path}` })) })));
        if (!c.tip(on)) await c.ask({ do: 'branch', name: on, at: now.shows });
        q = { do: 'write', branch: on, seen: now.shows, changes, text: messageOf(this.d), by };
      }
      return c.ask<Answered>(q);
    });
    this.busy.set(false);
    if (!(await this.u().done(r, `Saved on ${on}`, { from: 'your changes', into: on, again: (solved) => c.ask<Answered>({ ...q, solved }) }))) return;
    const propose = !!this.d.on();
    this.d.title.set('');
    this.d.why.set('');
    this.d.on.set('');
    if (propose) this.u().propose(on);
  }
}
@Component({
  selector: 'g-changes-side',
  template: `
    <section class="part"><h3>What was done</h3><input #t class="field" aria-label="Title" [value]="d().title()" (input)="d().title.set(t.value)" /><h3 [style]="'margin-top: 8px'">Why</h3><textarea #w class="field" rows="5" aria-label="Why" [value]="d().why()" (input)="d().why.set(w.value)"></textarea></section>
    <section class="part"><h3>Where</h3>
      <label class="tick"><input type="radio" name="where" [checked]="!d().on()" [disabled]="guard() > 0" (change)="d().on.set('')" /><span>on {{ branch() }}</span>@if (guard()) {<span class="small">only by a proposal, {{ branch() }} has a rule</span>}</label>
      <label class="tick"><input type="radio" name="where" [checked]="!!d().on()" (change)="d().on.set(first())" /><span>on a new branch, then propose it</span></label>
      @if (d().on()) {
        <input #b class="field gap" aria-label="New branch" [value]="d().on()" (input)="d().on.set(b.value.trim())" />
        <p class="small">The work folder goes on showing {{ branch() }}. The changes stay in it, too, until the proposal is merged.</p>
      }
    </section>
    <section class="part line" [style]="'justify-content: space-between'"><span class="mut">By</span><b>{{ u().user() }}</b></section>
  `,
})
export class ChangesSide extends GitSide {
  protected readonly d = computed(() => draft(this.page()));
  protected readonly branch = computed(() => this.c().now()?.branch ?? '');
  protected readonly guard = computed(() => this.c().guarded(this.branch()));
  protected first(): string {
    return this.d().title().toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '').slice(0, 30) || `from-${this.u().user() || 'here'}`;
  }
}

/** Others have saved on the branch since the work folder was laid out. */
@Component({
  selector: 'g-faster',
  imports: [List],
  template: `
    <div class="body">
      <div class="head"><h1>{{ branch() }} has gone on</h1><span class="mut">while you were writing</span></div>
      <div class="note"><b>{{ who() }} saved {{ plural(theirs().length, 'commit') }} on {{ branch() }} since you began.</b><span>Your changes are put together with {{ theirs().length === 1 ? 'it' : 'them' }}. Nothing of either is written over.</span></div>
      <v-list [whole]="true" name="Files" [height]="40" [rows]="rows()" [cols]="cols" [icon]="icon" [picks]="false" [none]="files.isLoading() ? 'Comparing ..' : 'No file.'" />
      <p class="small gap">Different lines of the same file fit together by themselves. For the same lines you will be asked.</p>
    </div>
    <div class="foot"><span class="said">{{ plural(rows().length, 'file') }}{{ same() ? ', ' + same() + ' changed by both' : '' }}</span>
      @if (theirs()[0]; as k) {
        <button type="button" class="btn" (click)="u().commit(k.id)">Look at the commit of {{ k.name }}</button>
      }
      <button type="button" class="btn main" [disabled]="busy() || !title()" (click)="save()">Save both together</button></div>
  `,
})
export class Faster extends GitPage {
  protected readonly plural = plural;
  protected readonly busy = signal(false);
  private readonly d = computed(() => {
    const p = this.shell.pages().find((x) => x.key === 'changes' && x.use === this.u());
    return p ? draft(p) : null;
  });
  protected readonly title = computed(() => this.d()?.title().trim() ?? '');
  protected readonly branch = computed(() => this.c().now()?.branch ?? '');
  /** Commits of the branch that the work folder does not show. */
  protected readonly theirs = computed(() => {
    const c = this.c();
    const seen = new Set<string>();
    const walk = [c.now()?.shows ?? ''];
    while (walk.length) {
      const id = walk.pop()!;
      if (!id || seen.has(id)) continue;
      seen.add(id);
      walk.push(...(c.commit(id)?.parents ?? []));
    }
    const out = [];
    const next = [c.tip(this.branch())];
    while (next.length) {
      const id = next.pop()!;
      const k = id && !seen.has(id) ? c.commit(id) : undefined;
      if (!k) continue;
      seen.add(id);
      out.push(k);
      next.push(...k.parents);
    }
    return out;
  });
  protected readonly who = computed(() => {
    const n = [...new Set(this.theirs().map((k) => k.name))];
    return `${n.join(' and ')} ${n.length > 1 ? 'have' : 'has'}`;
  });
  protected readonly files = resource({ params: () => ({ from: this.c().now()?.shows, to: this.branch(), i: this.c().info() }), loader: ({ params: p }) => (p.from ? this.c().ask<{ files: readonly Changed[] }>({ do: 'diff', from: p.from, to: p.to }) : Promise.resolve({ files: [] })) });
  protected readonly rows = computed(() => {
    const t = new Map((this.files.hasValue() ? this.files.value().files : []).map((f) => [f.path, f]));
    const m = new Map(this.c().changed().map((f) => [f.path, f]));
    return [...new Set([...m.keys(), ...t.keys()])].sort().map((path) => ({ path, you: m.get(path)?.what ?? '', they: t.get(path)?.what ?? '' }));
  });
  protected readonly same = computed(() => this.rows().filter((r) => r.you && r.they).length);
  protected readonly icon = (r: { readonly path: string }) => iconOf(r.path);
  protected readonly cols: readonly Col<{ readonly path: string; readonly you: string; readonly they: string }>[] = [
    { title: 'File', grow: 2, text: (r) => r.path },
    { title: 'You', width: 150, text: (r) => r.you },
    { title: 'Others', width: 150, text: (r) => r.they },
    { title: '', width: 180, look: 'mut', text: (r) => (r.you && r.they ? 'put together line by line' : 'fits') },
  ];
  constructor() {
    super();
    effect(() => this.u().status.set(`${this.branch()} has gone on, nothing is lost`));
  }
  protected async save(): Promise<void> {
    const c = this.c();
    const d = this.d()!;
    this.busy.set(true);
    const q = { do: 'save', desk: c.desk(), text: messageOf(d), by: { name: this.u().user() } };
    const into = this.branch();
    const r = await this.shell.try(() => c.ask<Answered>(q));
    this.busy.set(false);
    if (await this.u().done(r, `Saved on ${into}`, { from: 'your changes', into, again: (solved) => c.ask<Answered>({ ...q, solved }) })) {
      d.title.set('');
      d.why.set('');
      this.shut();
    }
  }
}
@Component({
  selector: 'g-faster-side',
  imports: [Kv],
  template: `
    <section class="part"><h2 [style]="'margin-bottom: 8px'">Two commits</h2><v-kv [of]="[['Yours', 'your changes'], ['Then', 'both put together'], ['On', c().now()?.branch ?? '']]" /></section>
    <section class="part"><h3>If you would rather look first</h3><p class="small">Close this. Your changes stay in the work folder, unsaved, until you come back.</p></section>
  `,
})
export class FasterSide extends GitSide {}
