import { Component, computed, effect, linkedSignal, resource, signal } from '@angular/core';
import { asText, moment, plural, size, utf8 } from '../../../../packages/common/data';
import { ask } from '../../../../packages/common/ui/ask';
import { chooseFile } from '../../../../packages/common/ui/files';
import { Icon } from '../../../../packages/common/ui/icon';
import { iconOf } from '../../../../packages/common/ui/icon-of';
import { Col, List } from '../../../../packages/common/ui/list';
import { Kv, Pick, RowOf, Rows, Tick } from '../../../../packages/common/ui/parts';
import { Place, nameOf, under } from '../../../../packages/common/wire/link';
import { Branch, Changed, Commit, Desk, short } from '../model';
import { GitPage, GitSide } from './base';
import { takeIn } from './begin';
import { onlyIn } from './branches';
import { whoMay } from './talks';

interface Line {
  readonly path: string;
  readonly line: number;
  readonly text: string;
}
/** A word in all files of a branch. */
@Component({
  selector: 'g-find',
  imports: [Pick, Tick, Icon, Rows],
  template: `
    <div class="body">
      <div class="head"><h1>Find in the code</h1></div>
      <div class="line" [style]="'margin-bottom: 20px'"><input #t class="field" [style]="'width: 360px'" autofocus aria-label="What to find" [value]="text()" (input)="text.set(t.value)" (keydown.enter)="go()" /><span class="mut">in</span><v-pick name="In" [of]="branches()" [(value)]="at" /><v-tick [(value)]="exact">large and small letters differ</v-tick><button type="button" class="btn main" [style]="'margin-left: auto'" [disabled]="!text().trim()" (click)="go()">Find</button></div>
      @if (found.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      }
      @for (f of files(); track f.path) {
        <div class="block"><div class="line" [style]="'margin-bottom: 8px'"><v-icon [name]="icon(f.path)" /><b>{{ f.path }}</b><span class="small">{{ plural(f.lines.length, 'line') }}</span></div>
          <div class="diff">
            @for (l of f.lines; track l.line) {
              <button type="button" class="code-line" [style]="'width: 100%'" (click)="one.set(l)" (dblclick)="open(l)" [class.marked]="one() === l"><span class="no">{{ l.line }}</span><span class="text">@for (p of parts(l.text); track $index) {<span [class]="p[1] ? 'hit' : ''">{{ p[0] }}</span>}</span></button>
            }
          </div>
        </div>
      } @empty {
        @if (asked()) {
          <p class="mut" [style]="'margin-bottom: 24px'">{{ found.isLoading() ? 'Looking ..' : 'It is nowhere in the files.' }}</p>
        }
      }
      @if (asked()) {
        <h3 [style]="'margin: 8px 0'">Look in other places</h3>
        <v-rows [of]="other()" [key]="300" />
        @for (k of texts(); track k.id) {
          <button type="button" class="row" (click)="u().commit(k.id)"><span class="mono" [style]="'width: 80px'">{{ short(k.id) }}</span><span class="val cut">{{ k.title }}</span><span class="mut">{{ k.name }}, {{ moment(k.ms) }}</span></button>
        }
      }
    </div>
    <div class="foot"><span class="said">Enter looks, a double click opens the line</span><button type="button" class="btn main" [disabled]="!one()" (click)="open(one()!)">Open the file</button></div>
  `,
})
export class FindCode extends GitPage {
  protected readonly plural = plural;
  protected readonly short = short;
  protected readonly moment = moment;
  protected readonly icon = iconOf;
  protected readonly text = signal('');
  protected readonly exact = signal(false);
  protected readonly at = linkedSignal(() => this.c().branch());
  protected readonly asked = signal<{ readonly text: string; readonly at: string; readonly exact: boolean } | null>(null);
  protected readonly one = signal<Line | null>(null);
  protected readonly texts = signal<readonly Commit[]>([]);
  protected readonly branches = computed(() => (this.c().info()?.branches ?? []).map((b) => [b.name, b.name] as const));
  protected readonly found = resource({ params: () => this.asked() ?? undefined, loader: ({ params: p }) => this.c().ask<{ lines: readonly Line[]; more: boolean }>({ do: 'find', at: p.at, text: p.text, ...(p.exact ? { case: true } : {}), most: 2000 }) });
  protected readonly files = computed(() => {
    const by = new Map<string, Line[]>();
    for (const l of this.found.hasValue() ? this.found.value().lines : []) by.set(l.path, [...(by.get(l.path) ?? []), l]);
    return [...by].map(([path, lines]) => ({ path, lines }));
  });
  protected readonly other = computed<readonly RowOf[]>(() => [
    { icon: 'commit', name: 'In the texts of commits', value: 'which commit speaks of it', go: true, run: () => this.commits() },
    { icon: 'clock', name: 'In what was ever changed', value: 'the engine cannot look there yet', go: true, run: null },
  ]);
  constructor() {
    super();
    effect(() => {
      const n = this.files().reduce((a, f) => a + f.lines.length, 0);
      if (this.asked()) this.u().status.set(`${plural(n, 'line')} in ${plural(this.files().length, 'file')}${this.found.value()?.more ? ', and more' : ''}`);
    });
  }
  protected go(): void {
    this.texts.set([]);
    if (this.text().trim()) this.asked.set({ text: this.text(), at: this.at(), exact: this.exact() });
  }
  private async commits(): Promise<void> {
    const l = await this.shell.try(() => this.c().ask<readonly Commit[]>({ do: 'log', at: this.asked()!.at, find: this.asked()!.text, most: 50 }));
    this.texts.set(l ?? []);
    if (l && !l.length) this.shell.say('No commit speaks of it');
  }
  protected parts(line: string): readonly (readonly [string, boolean])[] {
    const { text, exact } = this.asked()!;
    const hay = exact ? line : line.toLowerCase();
    const want = exact ? text : text.toLowerCase();
    const out: [string, boolean][] = [];
    let at = 0;
    for (let k = hay.indexOf(want); k >= 0; k = hay.indexOf(want, at)) {
      out.push([line.slice(at, k), false], [line.slice(k, k + want.length), true]);
      at = k + want.length;
    }
    out.push([line.slice(at), false]);
    return out;
  }
  protected open(l: Line): void {
    this.u().file(l.path, this.asked()!.at);
  }
}

type Tag = { readonly name: string; readonly commit: string };
const tag = signal('');
@Component({
  selector: 'g-tags',
  imports: [List],
  template: `
    <div class="body">
      <div class="head"><h1>Tags</h1><span class="mut">names for commits that stay</span></div>
      <v-list [whole]="true" name="Tags" [height]="44" [rows]="c().info()?.tags ?? []" [cols]="cols()" [icon]="icon" [chosen]="picked()" (chosenChange)="pick($event)" none="There is none." (opened)="u().commit($event.commit)" />
      <p class="small gap">A branch goes on with every commit. A tag stays where it is.</p>
    </div>
    @if (one(); as t) {
      <div class="foot"><span class="said">{{ t.name }} is chosen</span><button type="button" class="btn" (click)="out(t)">Take the files out ..</button><button type="button" class="btn main" (click)="u().compare(c().main(), t.name)">Compare with {{ c().main() }}</button></div>
    }
  `,
})
export class Tags extends GitPage {
  protected readonly one = computed(() => this.c().info()?.tags.find((t) => t.name === tag()) ?? null);
  protected readonly picked = computed<ReadonlySet<Tag>>(() => new Set(this.one() ? [this.one()!] : []));
  protected readonly icon = () => 'label' as const;
  protected readonly cols = computed<readonly Col<Tag>[]>(() => [
    { title: 'Name', text: (t) => t.name },
    { title: 'Commit', width: 110, look: 'mono', text: (t) => short(t.commit) },
    { title: 'What was done', grow: 2, text: (t) => this.c().commit(t.commit)?.title ?? '' },
    { title: 'When', width: 160, look: 'mut', text: (t) => moment(this.c().commit(t.commit)?.ms ?? 0) },
  ]);
  constructor() {
    super();
    effect(() => this.u().status.set(plural(this.c().info()?.tags.length ?? 0, 'tag')));
  }
  protected pick(s: ReadonlySet<Tag>): void {
    tag.set([...s][0]?.name ?? '');
  }
  /** All files of the tag, into a folder of this computer. */
  protected async out(t: Tag): Promise<void> {
    const to = await chooseFile(this.shell, { title: `The files of ${t.name}, into the folder`, want: 'folder', button: 'Into this folder' });
    if (!to) return;
    const c = this.c();
    let n = 0;
    const walk = async (path: string, stop: AbortSignal): Promise<void> => {
      for (const e of await c.ask<readonly { name: string; kind: string }[]>({ do: 'files', at: t.name, ...(path ? { path } : {}) }, undefined, stop)) {
        const p = under(path, e.name);
        if (e.kind === 'folder') await walk(p, stop);
        else if (e.kind === 'file' || e.kind === 'run') {
          const r = await c.read(t.name, p);
          // a file that is there already is refused by the service
          await c.link.use('file', { folder: to.folder, path: under(under(to.path, `${c.name}-${t.name}`), p) }, { do: 'write', folders: true }, { data: r.text !== undefined ? utf8(r.text) : Uint8Array.from(atob(r.base64 ?? ''), (x) => x.charCodeAt(0)), stop });
          n++;
        }
      }
    };
    if ((await this.shell.try(() => this.shell.job('git', `Files of ${t.name}`, (stop) => walk('', stop).then(() => true)))) !== undefined) this.shell.say(`${plural(n, 'file')} ${n === 1 ? 'is' : 'are'} in ${c.name}-${t.name}`);
  }
}
@Component({
  selector: 'g-tag-side',
  imports: [Pick, Kv],
  template: `
    <section class="part"><h3>Name</h3><input #n class="field" aria-label="Name" [value]="name()" (input)="name.set(n.value.trim())" /><h3>For</h3><v-pick name="For" [of]="places()" [(value)]="at" /><button type="button" class="btn main" [style]="'width: 100%'" [disabled]="!name()" (click)="go()">Give the tag</button></section>
    @if (one(); as t) {
      <section class="part"><h3>Since {{ t.name }}</h3><v-kv [of]="[['Commits', '' + since().length], ['Files changed', files.value() === undefined ? '..' : '' + files.value()!.files.length]]" /><button type="button" class="link amb" (click)="drop(t)">Delete {{ t.name }} ..</button></section>
    }
  `,
})
export class TagSide extends GitSide {
  protected readonly name = signal('');
  protected readonly at = linkedSignal(() => this.c().main());
  protected readonly places = computed(() => (this.c().info()?.branches ?? []).map((b) => [b.name, `${b.name}, ${short(b.commit)}`] as const));
  protected readonly one = computed(() => this.c().info()?.tags.find((t) => t.name === tag()) ?? null);
  protected readonly since = computed(() => (this.one() ? onlyIn(this.c(), this.c().main(), this.one()!.commit) : []));
  protected readonly files = resource({ params: () => (this.one() ? { from: this.one()!.commit, to: this.c().main() } : undefined), loader: ({ params: p }) => this.c().ask<{ files: readonly Changed[] }>({ do: 'diff', ...p, most: 1 }) });
  protected async go(): Promise<void> {
    if (await this.u().does({ do: 'tag', name: this.name(), at: this.at() }, `${this.name()} is given`)) (tag.set(this.name()), this.name.set(''));
  }
  protected async drop(t: Tag): Promise<void> {
    if ((await ask(this.shell, `Delete ${t.name}?`, ['Only the name goes. A commit that no branch leads to any more goes with the next putting together.'], [['Keep it'], ['Delete it', true]])) === 1) await this.u().does({ do: 'tag', name: t.name, drop: true }, `${t.name} is gone`);
  }
}

const ruled = signal('');
@Component({
  selector: 'g-rules',
  imports: [List, Tick],
  template: `
    <div class="body">
      <div class="head"><h1>Rules</h1><span class="mut">what may go into which branch</span></div>
      <v-list [whole]="true" name="Rules" [height]="46" [rows]="c().info()?.branches ?? []" [cols]="cols" [icon]="icon" [chosen]="picked()" (chosenChange)="pick($event)" />
      <h2 [style]="'margin: 28px 0 12px'">{{ one()?.name }}</h2>
      <v-tick [(value)]="only">only by a proposal</v-tick>
      <label class="line" [style]="'margin: 6px 0 6px 26px'"><span class="mut">Others who have to say yes</span><input #n class="field" [style]="'width: 80px'" type="number" min="1" max="99" [disabled]="!only()" [value]="yes()" (input)="yes.set(+n.value)" /></label>
      <p class="small" [style]="'margin-left: 26px'">One no holds it up, until that person says something else. New commits ask for a new yes.</p>
      <div class="note plain"><b>What such a rule can do, and what not</b><span>Vcol keeps to it here, in the commands and on your server. Someone who may write the file .vcol itself with other programs can go round it. Who may do that is said by the rights of the folder .vgit.</span></div>
    </div>
    <div class="foot"><span class="said">Only the owner of .vgit can change this</span><button type="button" class="btn main" [disabled]="!one() || want() === one()!.yes" (click)="save()">Save</button></div>
  `,
})
export class Rules extends GitPage {
  protected readonly one = computed(() => this.c().info()?.branches.find((b) => b.name === (ruled() || this.c().main())) ?? null);
  protected readonly picked = computed(() => new Set(this.one() ? [this.one()!] : []));
  protected readonly only = linkedSignal(() => (this.one()?.yes ?? 0) > 0);
  protected readonly yes = linkedSignal(() => this.one()?.yes || 1);
  protected readonly want = computed(() => (this.only() ? Math.max(1, this.yes()) : 0));
  protected readonly icon = (b: Branch) => (b.yes ? ('lock' as const) : ('branch' as const));
  protected readonly cols: readonly Col<Branch>[] = [
    { title: 'Branch', text: (b) => b.name },
    { title: 'Saving straight into it', width: 280, text: (b) => (b.yes ? 'no, only by a proposal' : 'yes') },
    { title: 'Others who have to say yes', width: 220, text: (b) => (b.yes ? String(b.yes) : 'none') },
  ];
  constructor() {
    super();
    effect(() => {
      const b = this.c().info()?.branches.find((x) => x.yes);
      this.u().status.set(b ? `${b.name}: ${b.yes === 1 ? 'one other person has' : `${b.yes} others have`} to say yes` : 'No branch has a rule');
    });
  }
  protected pick(s: ReadonlySet<Branch>): void {
    ruled.set([...s][0]?.name ?? '');
  }
  protected async save(): Promise<void> {
    await this.u().does({ do: 'guard', name: this.one()!.name, yes: this.want() }, 'The rule holds now');
  }
}
@Component({
  selector: 'g-rules-side',
  imports: [Icon],
  template: `
    <section class="part"><h3>Taken from the rights of .vgit</h3>
      @if (all.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      }
      @for (p of all.value() ?? []; track p.name) {
        <div class="line" [style]="'min-height: 30px; margin: 0'"><v-icon name="person" /><span [style]="'flex: 1'">{{ p.name }}</span><span class="mut">{{ p.owner ? 'owner' : p.may.includes('write') ? 'reads and writes' : p.may.includes('read') ? 'reads' : 'nothing' }}</span></div>
      }
    </section>
    <section class="part"><p class="small">They are changed in the app File System, at the folder .vgit. Reading .vgit means reading every earlier state of every file of this code.</p></section>
  `,
})
export class RulesSide extends GitSide {
  protected readonly all = resource({ params: () => this.c().folder, loader: () => whoMay(this.c()) });
}

/** Where the files of a branch lie, to work on them. */
@Component({
  selector: 'g-desks',
  imports: [List, Pick, Icon],
  template: `
    <div class="body">
      <div class="head"><h1>Work folders</h1><span class="mut">where the files of a branch lie, to work on them</span></div>
      <v-list [whole]="true" name="Work folders" [height]="46" [rows]="c().info()?.desks ?? []" [cols]="cols()" [icon]="icon" [chosen]="picked()" (chosenChange)="pick($event)" />
      <p class="small gap">Any program can work in them when the file system is connected as a folder. An unsaved change is never written over.</p>
      <h2 [style]="'margin: 36px 0 12px'">New work folder</h2>
      <div class="rows"><label class="row"><v-icon name="folder" /><span class="key">Folder</span><input #p [value]="path()" (input)="path.set(p.value.trim())" placeholder="/home/anna/labels" /></label><div class="row"><v-icon name="branch" /><span class="key">Branch</span><v-pick name="Branch" [of]="branches()" [(value)]="branch" /></div></div>
      <button type="button" class="btn main gap" [disabled]="!path().startsWith('/') || path().length < 2" (click)="lay()">Lay the files there</button>
    </div>
    @if (c().now(); as d) {
      <div class="foot"><span class="said">{{ d.path }} is chosen</span><button type="button" class="btn" [disabled]="d.path === c().folder" (click)="drop(d)">No longer a work folder ..</button><button type="button" class="btn main" [disabled]="!d.behind" (click)="u().does({ do: 'fresh', desk: d.path }, d.path + ' shows the newest state')">Get the newest state</button></div>
    }
  `,
})
export class Desks extends GitPage {
  protected readonly path = signal('');
  protected readonly branch = linkedSignal(() => this.c().branch());
  protected readonly branches = computed(() => (this.c().info()?.branches ?? []).map((b) => [b.name, b.name] as const));
  protected readonly picked = computed(() => new Set(this.c().now() ? [this.c().now()!] : []));
  protected readonly icon = () => 'folderin' as const;
  private readonly open = resource({
    params: () => this.c().info()?.desks,
    loader: async ({ params: all }) => new Map(await Promise.all(all.map((d) => this.c().ask<{ files: readonly unknown[] }>({ do: 'changed', desk: d.path }).then((r) => [d.path, r.files.length] as const, () => [d.path, -1] as const)))),
  });
  protected readonly cols = computed<readonly Col<Desk>[]>(() => {
    const n = this.open.hasValue() ? this.open.value() : null;
    return [
      { title: `Folder in ${this.u().holds}`, grow: 2, text: (d) => d.path },
      { title: 'Branch', width: 150, text: (d) => d.branch },
      { title: 'Shows', width: 100, look: 'mono', text: (d) => short(d.shows) },
      { title: 'Behind', width: 130, text: (d) => (d.behind ? `by ${plural(onlyIn(this.c(), d.branch, d.shows).length, 'commit')}` : 'no') },
      { title: 'Not saved', width: 120, text: (d) => (!n ? '..' : (n.get(d.path) ?? 0) < 0 ? 'not readable' : n.get(d.path) ? plural(n.get(d.path)!, 'file') : 'nothing') },
    ];
  });
  constructor() {
    super();
    effect(() => this.u().status.set(plural(this.c().info()?.desks.length ?? 0, 'work folder')));
  }
  protected pick(s: ReadonlySet<Desk>): void {
    const d = [...s][0];
    if (!d || d.path === this.c().desk()) return;
    this.c().desk.set(d.path);
    void this.u().again();
  }
  protected async lay(): Promise<void> {
    if (await this.u().does({ do: 'desk', path: this.path(), branch: this.branch() }, `The files of ${this.branch()} are in ${this.path()}`)) this.path.set('');
  }
  protected async drop(d: Desk): Promise<void> {
    if ((await ask(this.shell, `${d.path} is no longer a work folder?`, ['It becomes a folder like any other. Its files stay, saved or not.'], [['Leave it'], ['No longer', true]])) === 1) await this.u().does({ do: 'desk', path: d.path, drop: true }, `${d.path} is a folder like any other`);
  }
}
@Component({
  selector: 'g-desk-side',
  imports: [Kv],
  template: `
    @if (c().now(); as d) {
      <section class="part"><v-kv [of]="[['Branch', d.branch], ['Shows', short(d.shows)], ['Newest', short(c().tip(d.branch))]]" /></section>
      <section class="part"><h3>Newest state</h3><p class="small">{{ d.behind ? plural(more().length, 'commit') + ' would be laid there.' : 'It is there already.' }} {{ c().changed().length ? plural(c().changed().length, 'file') + ' that are not saved lie in the way.' : 'Nothing unsaved lies in the way.' }}</p><button type="button" class="link" (click)="u().changes()">Look at its changes</button></section>
    }
  `,
})
export class DeskSide extends GitSide {
  protected readonly short = short;
  protected readonly plural = plural;
  protected readonly more = computed(() => (this.c().now() ? onlyIn(this.c(), this.c().now()!.branch, this.c().now()!.shows) : []));
}

/** Code goes to another Git, or comes from one. */
@Component({
  selector: 'g-give',
  imports: [Rows],
  template: `
    <div class="body">
      <div class="head"><h1>Give out and take in</h1><span class="mut">code that goes to another Git, or comes from one</span></div>
      <div class="two" [style]="'align-items: start; gap: 32px'">
        <div>
          <h2 [style]="'margin-bottom: 10px'">Give out</h2>
          @if (u().code(); as c) {
            <v-rows [of]="gives()" [key]="100" />
            <div class="line gap" [style]="'align-items: flex-start'"><div [style]="'flex: 1'"><p class="small">Every Git can read it:</p><code>git clone {{ name() }}</code></div><button type="button" class="btn main" [disabled]="!where()" (click)="give()">Give out</button></div>
          } @else {
            <p class="mut">Open a folder with a history first.</p>
          }
        </div>
        <div>
          <h2 [style]="'margin-bottom: 10px'">Take in</h2>
          <v-rows [of]="takes()" [key]="100" />
          <div class="line gap"><p class="small" [style]="'flex: 1'">Its hooks and settings are not taken along.</p><button type="button" class="btn main" [disabled]="!from()" (click)="take()">Take in</button></div>
        </div>
      </div>
      <h2 [style]="'margin: 32px 0 10px'">What comes along</h2>
      <table class="plain"><thead><tr><th></th><th>Give out</th><th>Take in</th></tr></thead><tbody>
        @for (r of along; track r[0]) {
          <tr><td>{{ r[0] }}</td><td>{{ r[1] }}</td><td>{{ r[2] }}</td></tr>
        }
      </tbody></table>
    </div>
    <div class="foot"><span class="said">To send code over the network, use your own Git with the file you gave out</span></div>
  `,
})
export class GiveTake extends GitPage {
  protected readonly where = signal<Place | null>(null);
  protected readonly from = signal<Place | null>(null);
  protected readonly name = computed(() => (this.where() ? nameOf(this.where()!.path) : `${this.u().code()?.name ?? 'code'}.bundle`));
  protected readonly gives = computed<readonly RowOf[]>(() => [{ icon: 'branch', name: 'What', value: 'all branches and tags' }, { icon: 'pack', name: 'As', value: 'a bundle, one file' }, { icon: 'folder', name: 'Where', value: this.where() ? this.said(this.where()!) : 'choose where ..', now: !this.where(), run: () => this.to() }]);
  protected readonly takes = computed<readonly RowOf[]>(() => [
    { icon: 'folderin', name: 'From', value: this.from() ? this.said(this.from()!) : 'a repository of this computer ..', run: () => this.source('folder') },
    { icon: 'pack', name: 'or', value: 'a bundle ..', run: () => this.source('file') },
    { icon: 'drive', name: 'Into', value: `a new folder of ${this.u().holds}`, note: 'asked next' },
  ]);
  protected readonly along = [['Branches, tags, commits', 'yes', 'yes'], ['Proposals and what was said', 'no, Git has no place for it', 'there are none'], ['Files that are not saved', 'no', 'no'], ['Submodules, Git LFS', 'only their names', 'only their names']] as const;
  constructor() {
    super();
    effect(() => this.u().status.set('Nothing goes over the network'));
  }
  private said(p: Place): string {
    return [this.shell.folderName(p.folder), ...p.path.split('/').filter(Boolean)].join(' / ');
  }
  private async to(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'Give out', want: 'new', first: `${this.u().code()!.name}.bundle`, end: '.bundle', button: 'Take this' });
    if (p) this.where.set(p);
  }
  private async source(want: 'file' | 'folder'): Promise<void> {
    const p = await chooseFile(this.shell, { title: want === 'file' ? 'A bundle' : 'A repository', want, button: 'Take this' });
    if (p) this.from.set(p);
  }
  protected async give(): Promise<void> {
    const r = await this.shell.try(() => this.shell.job('git', `Give out ${this.name()}`, (stop) => this.u().code()!.ask<{ bytes: number }>({ do: 'give' }, this.where()!, stop)));
    if (r) this.shell.say(`${this.name()} is written, ${size(r.bytes)}`);
  }
  protected async take(): Promise<void> {
    if (await takeIn(this.u(), this.shell, this.from()!)) this.from.set(null);
  }
}

interface Old {
  readonly no: number;
  readonly said: string;
  readonly by: string;
  readonly ms: number;
  /** What bringing back would do. */
  readonly back: readonly { readonly name: string; readonly commit: string }[];
}
interface Stored {
  readonly main: string;
  readonly branches: readonly { readonly name: string; readonly commit: string }[];
  readonly tags: readonly { readonly name: string; readonly commit: string }[];
}
/** What the names were before, read from the states that the history keeps of itself. */
function between(was: Stored, now: Stored): { readonly said: string; readonly back: Old['back'] } {
  const said: string[] = [];
  const back: { name: string; commit: string }[] = [];
  for (const [kind, a, b] of [['branch', was.branches, now.branches], ['tag', was.tags, now.tags]] as const) {
    for (const x of a) {
      const y = b.find((r) => r.name === x.name);
      if (y?.commit === x.commit) continue;
      said.push(y ? `saved on ${x.name}` : `${kind} ${x.name} deleted`);
      if (!y && kind === 'branch') back.push(x);
    }
    for (const y of b) if (!a.some((r) => r.name === y.name)) said.push(`${kind} ${y.name} made`);
  }
  if (was.main !== now.main) said.push(`${now.main} became the main branch`);
  return { said: said.join(', ') || 'work folders or rules', back };
}
@Component({
  selector: 'g-room',
  imports: [List],
  template: `
    <div class="body">
      <div class="head"><h1>Room and care</h1><span class="mut">of {{ c().name }}</span></div>
      <div class="line" [style]="'align-items: flex-start; gap: 0; margin-bottom: 32px'">
        @for (n of numbers(); track n[0]) {
          <div [style]="'flex: 1'"><div class="mut">{{ n[0] }}</div><div [style]="'margin: 2px 0; font: 700 22px/30px var(--sans)'">{{ n[1] }}</div><div class="small">{{ n[2] }}</div></div>
        }
      </div>
      <h2>Put together</h2>
      <p class="mut" [style]="'margin: 6px 0 12px'">All packs become one, and what no branch, tag or work folder leads to any more goes.</p>
      <button type="button" class="btn main" [disabled]="busy()" (click)="clean()">Put together</button>
      <h2 [style]="'margin: 32px 0 10px'">Older states of branches and tags <span class="mut">to go back to, if one was deleted or moved by mistake</span></h2>
      <v-list [whole]="true" name="Older states" [rows]="old.value() ?? []" [cols]="cols" [(chosen)]="chosen" [none]="old.isLoading() ? 'Reading ..' : 'There is none.'" />
      <p class="small gap">The last 50 are kept.</p>
    </div>
    <div class="foot"><span class="said">{{ one() ? 'State ' + one()!.no + ' is chosen' : '' }}</span>
      @if (one()?.back?.length) {
        <button type="button" class="btn main" (click)="bring(one()!)">Bring {{ one()!.back[0]!.name }} back ..</button>
      }
    </div>
  `,
})
export class Room extends GitPage {
  protected readonly plural = plural;
  protected readonly busy = signal(false);
  protected readonly chosen = signal<ReadonlySet<Old>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  protected readonly numbers = computed(() => {
    const i = this.c().info();
    return [['All commits', size(i?.bytes ?? 0), plural(this.c().commits().length, 'commit')], ['Packs', String(i?.packs ?? 0), 'one for each saving'], ['Files of now', String(this.c().files()), 'in the folder of the code'], ['Private copy', 'on this computer', 'holds nothing that is not in the .vcol']] as const;
  });
  protected readonly cols: readonly Col<Old>[] = [
    { title: 'State', width: 80, look: 'mono', text: (o) => String(o.no) },
    { title: 'What was done', text: (o) => o.said },
    { title: 'By', width: 120, look: 'mut', text: (o) => o.by },
    { title: 'When', width: 160, look: 'mut', text: (o) => moment(o.ms) },
  ];
  protected readonly old = resource({
    params: () => this.c().info()?.no,
    loader: async () => {
      const c = this.c();
      const dir = `${c.folder === '/' ? '' : c.folder}/.vgit/state`;
      const [l, users] = await Promise.all([c.link.use<readonly { name: string; owner: number; mtime_ms: number }[]>('fs', c.place, { do: 'list', path: dir }), c.link.use<{ users: readonly { id: number; name: string }[] }>('fs', c.place, { do: 'facts' })]);
      const all = l.map((e) => ({ e, no: parseInt(e.name, 10) })).filter((x) => x.no > 0).sort((a, b) => a.no - b.no);
      const texts = await Promise.all(all.map(async (x) => JSON.parse(asText(await c.link.useBytes('fs', c.place, { do: 'read', path: `${dir}/${x.e.name}` }))) as Stored));
      return all.slice(1).map((x, k): Old => ({ no: x.no, ms: x.e.mtime_ms, by: users.users.find((u) => u.id === x.e.owner)?.name ?? '', ...between(texts[k]!, texts[k + 1]!) })).reverse();
    },
  });
  constructor() {
    super();
    effect(() => this.u().status.set(size(this.c().info()?.bytes ?? 0)));
  }
  protected async clean(): Promise<void> {
    this.busy.set(true);
    if ((await this.shell.try(() => this.shell.job('git', `Put ${this.c().name} together`, (stop) => this.c().ask({ do: 'clean' }, undefined, stop).then(() => true)))) !== undefined) {
      await this.u().again();
      this.shell.say(`It takes ${size(this.c().info()?.bytes ?? 0)} now`);
    }
    this.busy.set(false);
  }
  protected async bring(o: Old): Promise<void> {
    for (const b of o.back) if (!(await this.u().does({ do: 'branch', name: b.name, at: b.commit }, `${b.name} is back`))) return;
  }
}
@Component({
  selector: 'g-room-side',
  imports: [Kv],
  template: `
    <section class="part"><v-kv [of]="[['Program', u().program()?.found ? 'git, on this computer' : 'none'], ['Version', u().program()?.version || 'not told'], ['State', u().program()?.on ? 'on' : 'off']]" /></section>
    <section class="part"><h3>Private copy</h3><p class="small">Lies in the folder for caches of the account of the service. Holds only what is in {{ u().holds }}, too, and is made anew when it is missing.</p><button type="button" class="btn" (click)="away()">Remove it now</button></section>
  `,
})
export class RoomSide extends GitSide {
  protected async away(): Promise<void> {
    if ((await this.shell.try(() => this.c().ask({ do: 'info', keep: false }).then(() => true))) !== undefined) this.shell.say('The private copy is removed');
  }
}
