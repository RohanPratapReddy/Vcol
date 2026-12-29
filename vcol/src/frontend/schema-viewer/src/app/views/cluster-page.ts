import { Component, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { Node, SLOTS, Span, addressOf, addressProblem, nodeNameProblem, sizeOf, spanWord, spansWord, text, within } from '../data/cluster';
import { count, plural } from '../data/format';
import { Cluster, ClusterWindow, clusterMessage } from '../state/cluster';
import type { OpenFile } from '../state/files';
import { Places } from '../state/places';
import { Workspace } from '../state/workspace';
import { Dialog } from '../ui/dialog';
import { Icon } from '../ui/icon';
import { Menu, MenuItem } from '../ui/menu';
import { Sql } from '../ui/sql';
import { Connection } from '../wire/connection';
import { NODE } from '../wire/messages';

interface Piece {
  readonly span: Span;
  /** node-0 .. node-5, moving or gap. */
  readonly look: string;
  readonly title: string;
  readonly width: number;
  readonly word: string;
}

/** A band of more pieces would show nothing any more. */
const PIECES = 400;
const COLOURS = 6;

/** The keys of the file spread over several files or computers: who has which slots, and what is on its way. */
@Component({
  selector: 'v-cluster-page',
  imports: [Icon, Menu],
  host: { class: 'cluster-page' },
  template: `
    @if (!map() || file().locked()) {
      <div class="message"><p role="status">{{ file().locked() ? 'Log in to see the cluster.' : (cluster.problem() ?? 'Looking') }}</p></div>
    } @else if (map()!.mode === 'off') {
      <h1>Cluster of {{ file().name }}</h1>
      <p>Off. This file has all the keys.</p>
      @if (closed(); as c) {
        <p class="warn-text">{{ c }}</p>
      }
      <h2>Spread the keys over</h2>
      <div class="cluster-ways">
        <div><b>several computers</b><p>Each computer holds a part of the keys. They find each other by name.</p><button type="button" class="button" [disabled]="!!closed()" (click)="open('net')">Turn on</button></div>
        <div><b>several files</b><p>All files are on {{ file().far ? 'the computer of the file, and it is switched on there' : 'this computer' }}.</p><button type="button" class="button" [disabled]="!!closed() || file().far" (click)="open('files')">Turn on</button></div>
      </div>
      <p class="mid">At first this file keeps all the keys. Nothing moves until you add a node and move slots. It can be switched off again when no other node is left.</p>
      <p class="mid">This is about keys, as commands beginning with KEY use them. Tables stay where they are.</p>
    } @else {
      <div class="cluster-head">
        <div>
          <h1>Cluster of {{ file().name }}</h1>
          <p>{{ about() }}</p>
        </div>
        <span class="form-gap"></span>
        <button type="button" class="button" [disabled]="!!closed()" title="Tells every node what is so now, and finishes what was cut off" (click)="run('CLUSTER SYNC')">Sync</button>
        <button type="button" class="button" [disabled]="!!closed() || map()!.nodes.length < 2" (click)="open('move')">Move slots</button>
        @if (map()!.nodes.length === 1) {
          <button type="button" class="button" [disabled]="!!closed()" (click)="off()">Turn off</button>
        }
      </div>
      @if (closed(); as c) {
        <p class="warn-text">{{ c }}</p>
      }
      @if (problem() ?? cluster.problem(); as p) {
        <p class="bad-text" role="alert">{{ p }}</p>
      }
      @if (cluster.said(); as s) {
        <p class="warn-text" role="status">{{ s }}</p>
      }
      @if (band(); as b) {
        <div class="band" role="img" [attr.aria-label]="'Slots 0 to 16383: ' + bandWords()">
          @for (p of b; track p.span[0]) {
            <span [class]="p.look" [title]="p.title" [style.flex-grow]="p.width">{{ p.word }}</span>
          }
        </div>
        <div class="band-ends mid"><span>0</span><span>16383</span></div>
      }
      @for (m of map()!.moving; track m.from + m.to) {
        <p><b>{{ spans(m.spans) }}</b> {{ size(m.spans) === 1 ? 'is' : 'are' }} moving from {{ name(m.from) }} to {{ name(m.to) }}.</p>
      }
      @for (g of map()!.gaps.slice(0, 3); track g[0]) {
        <p class="warn-text">Slots {{ word(g) }} belong to nobody: their keys cannot be read or written.</p>
      }

      @if (going() || map()!.moving.length) {
        <section class="moving" aria-label="Moving">
          <h2>Moving</h2>
          <ol>
            @for (s of steps; track s; let k = $index) {
              <li [class.now]="stage() === k"><span>{{ s }}</span><span class="mid">{{ k < stage() ? 'done' : k > stage() ? 'waiting' : going() ? 'now' : 'cut off, or done by somebody else now' }}</span></li>
            }
          </ol>
          <p class="mid">Until it is done these keys can be read, but not changed. If it is cut off, nothing is lost: Sync finishes it.</p>
          @if (!going()) {
            <button type="button" class="button" [disabled]="!!closed()" (click)="giveUp()">Give the move up</button>
          }
        </section>
      }

      <div class="cluster-title">
        <h2>Nodes</h2>
        <button type="button" class="plain small" title="Add a node" aria-label="Add a node" [disabled]="!!closed()" (click)="open('add')"><v-icon name="plus" /></button>
      </div>
      <table class="lines nodes">
        <thead><tr><th>Name</th><th>Slots</th><th class="num">Number</th><th>Live copies</th><th><span class="unseen">Actions</span></th></tr></thead>
        <tbody>
          @for (n of map()!.nodes; track n.id; let k = $index) {
            <tr>
              <td><span class="node-dot" [class]="'node-' + (k % 6)"></span>{{ n.name }} @if (n.mine) {<span class="mid">this file</span>}</td>
              <td>{{ spans(n.spans) }}</td>
              <td class="num">{{ number(n.slots) }}</td>
              <td>
                @if (n.copies.length) {
                  {{ copies(n) }}
                } @else {
                  <span class="warn-text">none: if it fails, its keys cannot be reached</span>
                }
              </td>
              <td class="row-end">
                <span class="anchor">
                  <button type="button" class="plain small" [title]="'More for ' + n.name" [attr.aria-label]="'More for ' + n.name" aria-haspopup="menu" [attr.aria-expanded]="menu() === n.id" [disabled]="!!closed()" (click)="menu.set(menu() === n.id ? null : n.id)"><v-icon name="more" /></button>
                  @if (menu() === n.id) {
                    <v-menu [items]="items(n)" (closed)="menu.set(null)" />
                  }
                </span>
              </td>
            </tr>
          }
        </tbody>
      </table>

      <h2>Find a slot</h2>
      <form class="slot-find" (submit)="$event.preventDefault(); find(key.value)">
        <input #key class="field code" aria-label="Key" placeholder="Key, for example cart:42" autocomplete="off" spellcheck="false" />
        <button type="submit" class="button" [disabled]="!work.files.up(file())">Find</button>
        <span role="status">{{ found() }}</span>
      </form>
      <p class="mid">{{ rule }}</p>

      @if (map()!.mode === 'files') {
        <h2>Files</h2>
        <table class="lines nodes">
          <thead><tr><th>Name</th><th>File</th><th><span class="unseen">Actions</span></th></tr></thead>
          <tbody>
            @for (p of known()!.places; track p.id + p.name) {
              <tr><td>{{ p.name }}{{ p.copy ? ', live copy' : '' }}</td><td>{{ p.folder < 0 ? 'in none of the folders of this app' : places.nameOf(p.folder + ':' + p.path) }}</td>
                <td class="row-end">@if (p.folder >= 0) {<button type="button" class="link" [disabled]="!!closed()" [attr.aria-label]="p.name + ' was moved'" (click)="cluster.window.set({ file: file(), what: 'place', node: p.name })">Moved</button>}</td></tr>
            }
          </tbody>
        </table>
      } @else {
        <p class="mid">Nodes are shown by their names. IP address hidden: it is encrypted in the file, and only the computers of the cluster can read it.</p>
      }
    }
  `,
})
export class ClusterPage {
  readonly file = input.required<OpenFile>();
  protected readonly work = inject(Workspace);
  protected readonly cluster = inject(Cluster);
  protected readonly places = inject(Places);
  protected readonly menu = signal<string | null>(null);
  protected readonly found = signal('');
  protected readonly problem = signal<string | null>(null);
  protected readonly steps = ['Tell both nodes', 'Copy the keys', 'Hand over the slots', 'Delete the old keys'];
  protected readonly rule = 'If a key has a part in { }, only that part counts: cart:{42} and user:{42} are on the same node.';
  protected readonly known = computed(() => this.cluster.of(this.file()));
  protected readonly map = computed(() => this.known()?.map ?? null);
  protected readonly going = computed(() => (this.cluster.going()?.file === this.file() && this.cluster.going()!.words ? this.cluster.going() : null));
  /** Whether this move was seen under way: when it is not any more, only the old keys are left. */
  private readonly met = signal(false);
  protected readonly stage = computed(() => (this.map()?.moving.length ? 1 : this.met() ? 3 : 0));

  constructor() {
    effect(() => {
      const f = this.file();
      if (f.no() && !f.locked()) untracked(() => void this.cluster.load(f));
    });
    effect(() => {
      if (!this.going()) this.met.set(false);
      else if (this.map()?.moving.length) this.met.set(true);
    });
  }

  protected readonly closed = computed(() => {
    const f = this.file();
    if (!this.work.files.up(f)) return 'No connection.';
    if (this.map()?.mode === 'files' && f.far) return 'A cluster of files is changed on the computer where they are.';
    if (this.cluster.busy()) return this.going()?.words ?? 'A moment, please.';
    return this.work.files.fixed(f);
  });

  protected readonly about = computed(() => {
    const m = this.map()!;
    const covered = m.gaps.length ? `${count(SLOTS - sizeOf(m.gaps))} of ${count(SLOTS)} slots are covered.` : `All ${count(SLOTS)} slots are covered.`;
    const self = m.nodes.some((n) => n.mine) ? '' : ' This file is a live copy.';
    return `${plural(m.nodes.length, 'node')} ${m.mode === 'net' ? 'over the network' : 'in files of this computer'}. ${covered}${self}`;
  });

  protected readonly band = computed<readonly Piece[] | null>(() => {
    const m = this.map()!;
    const out: Piece[] = [];
    const put = (span: Span, look: string, name: string): void => {
      const width = span[1] - span[0] + 1;
      out.push({ span, look, title: `${spanWord(span)}: ${name}`, width, word: width > SLOTS / 12 ? name : '' });
    };
    m.nodes.forEach((n, k) => {
      const moves = m.moving.filter((x) => x.from === n.id);
      for (const s of n.spans) {
        let at = s[0];
        for (const x of moves.flatMap((x) => within(x.spans, s).map((span) => ({ span, to: x.to }))).sort((a, b) => a.span[0] - b.span[0])) {
          if (x.span[0] > at) put([at, x.span[0] - 1], `node-${k % COLOURS}`, n.name);
          put(x.span, 'moving-slots', `moving to ${this.name(x.to)}`);
          at = x.span[1] + 1;
        }
        if (at <= s[1]) put([at, s[1]], `node-${k % COLOURS}`, n.name);
      }
    });
    for (const g of m.gaps) put(g, 'gap', 'nobody');
    return out.length > PIECES ? null : out.sort((a, b) => a.span[0] - b.span[0]);
  });
  protected readonly bandWords = computed(() => this.map()!.nodes.map((n) => `${n.name} ${spansWord(n.spans)}`).join('; '));

  protected readonly name = (id: string): string => this.map()?.nodes.find((n) => n.id === id)?.name ?? 'a node that is not known here';
  protected readonly spans = spansWord;
  protected readonly word = spanWord;
  protected readonly size = sizeOf;
  protected readonly number = count;
  protected readonly copies = (n: Node): string => n.copies.map((c) => c.name + (c.mine ? ' (this file)' : '')).join(', ');

  protected open(what: ClusterWindow, node: string | null = null, copy?: string): void {
    this.cluster.window.set({ file: this.file(), what, node, ...(copy ? { copy } : {}) });
  }

  protected items(n: Node): MenuItem[] {
    const alone = this.map()!.nodes.length < 2;
    return [
      { label: 'Move slots', ...(n.slots && !alone ? { run: () => this.open('move', n.name) } : {}) },
      { label: 'Change the name', run: () => this.open('name', n.name) },
      { label: 'Add live copy', line: true, run: () => this.open('copy', n.name) },
      { label: 'Failover', ...(n.copies.length ? { run: () => this.open('failover', n.name) } : {}) },
      ...n.copies.map((c): MenuItem => ({ label: `${c.name} is no live copy any more`, run: () => this.ask(`Is ${c.name} no live copy of ${n.name} any more?`, 'Its file stays as it is, but the cluster does not count on it.', `CLUSTER REPLICATE ${text(n.name)} ${text(c.name)} DROP`, 'Take it out') })),
      { label: 'Take out', line: true, ...(n.slots || alone ? { note: n.slots ? 'move its slots first' : 'the only node' } : { run: () => this.ask(`Take ${n.name} out of the cluster?`, 'Its file stays as it is, without keys. It can join again.', `CLUSTER FORGET ${text(n.name)}`, 'Take out') }) },
    ];
  }

  private ask(title: string, words: string, sql: string, yes: string): void {
    const f = this.file();
    this.work.asking.set({
      title, text: words, sql, yes,
      run: async () => {
        try {
          await this.cluster.run(f, sql);
          return null;
        } catch (e) {
          return `Nothing was changed: ${clusterMessage(e)}`;
        }
      },
    });
  }

  protected off(): void {
    this.ask(`Turn off the cluster of ${this.file().name}?`, 'This file keeps all its keys.', 'CLUSTER MODE off', 'Turn off');
  }

  protected giveUp(): void {
    const spans = this.map()!.moving.flatMap((m) => m.spans);
    const f = this.file();
    this.work.asking.set({
      title: 'Give the move up?',
      text: `Slots ${spansWord(spans)} stay with the node that has them. What was copied already is deleted at the other one.`,
      sql: spans.slice(0, 5).map((s) => `CLUSTER SETSLOT '${s[0]}-${s[1]}' STABLE;`).join('\n'),
      yes: 'Give it up',
      run: async () => {
        try {
          for (const s of spans) await this.cluster.run(f, `CLUSTER SETSLOT '${s[0]}-${s[1]}' STABLE`);
          return null;
        } catch (e) {
          return clusterMessage(e);
        }
      },
    });
  }

  protected async run(sql: string): Promise<void> {
    this.problem.set(null);
    try {
      await this.cluster.run(this.file(), sql);
    } catch (e) {
      this.problem.set(clusterMessage(e));
    }
  }

  protected async find(key: string): Promise<void> {
    if (!key) return;
    try {
      const n = await this.cluster.slotOf(this.file(), key);
      const at = this.map()?.nodes.find((x) => x.spans.some(([a, b]) => a <= n && n <= b));
      this.found.set(`slot ${n} ${at ? `on ${at.name}` : 'of nobody'}`);
    } catch (e) {
      this.found.set(clusterMessage(e));
    }
  }
}

const TITLES: Readonly<Record<ClusterWindow, string>> = { files: 'A cluster of files', net: 'A cluster over the network', add: 'Add a node', move: 'Move slots', copy: 'Live copy', failover: 'Failover', name: 'Change the name', place: 'Where is it now?' };

/** The windows of the cluster: each says first what will be so, and then does one command. */
@Component({
  selector: 'v-cluster-window',
  imports: [Dialog, Sql],
  template: `
    @if (cluster.window(); as w) {
      <v-dialog [title]="titles[w.what] + (w.node && w.what !== 'move' ? ': ' + w.node : '')" (closed)="leave()">
        <form autocomplete="off" (submit)="$event.preventDefault(); go()">
          @if (w.what === 'files') {
            <p>{{ w.file.name }} becomes the first node and keeps all its keys. Other files of this computer can join then.</p>
          }
          @if (w.what === 'net') {
            <p>{{ w.file.name }} becomes the first node and keeps all its keys. The others reach it over a server, "vcol net serve", that runs on this file's computer. Say how they find it.</p>
          }
          @if (w.what === 'add') {
            <p>{{ mode() === 'files' ? 'A file without keys joins the cluster.' : 'A file without keys on another computer joins the cluster. A server has to run there, "vcol net serve", and the key of this computer needs the rights r, w and p there.' }} It gets no slots yet.</p>
          }
          @if (w.what === 'copy') {
            <p>A live copy is made first with "vcol replica" and follows its node. Here the cluster is told where it is, so that it can take over.</p>
          }
          @if (w.what === 'place') {
            <p>The file of {{ w.node }} has another name or stands in another folder now. Choose it there.</p>
          }
          @if (file() && (w.what === 'add' || w.what === 'copy' || w.what === 'place')) {
            <div class="dialog-field">Folder <span class="file-row"><span class="file-name">{{ places.nameOf(folder()) }}</span><button type="button" class="button" (click)="choose()">Choose</button></span></div>
            <label>File
              <select #s class="field" (change)="path.set(s.value)">
                <option value="" [selected]="!path()">{{ inside().length ? 'Choose a file' : 'There is no other file' }}</option>
                @for (f of inside(); track f) {
                  <option [value]="f" [selected]="f === path()">{{ f.slice(f.lastIndexOf('/') + 1) }}</option>
                }
              </select>
            </label>
          }
          @if (address()) {
            <label>Computer and port of the server <input #h class="field code" placeholder="data.example:7070" spellcheck="false" [value]="host()" (input)="host.set(h.value)" /></label>
            <label>File on that server <input #r class="field code" placeholder="folder/file.vcol" spellcheck="false" [value]="path()" (input)="path.set(r.value)" /></label>
            <label>Fingerprint of the key of the server <input #i class="field code" spellcheck="false" [value]="print()" (input)="print.set(i.value)" /></label>
            <p class="mid">An IP address is encrypted in the file and shown nowhere.</p>
          }
          @if (w.what === 'net' || w.what === 'add' || w.what === 'name') {
            <label>{{ w.what === 'name' ? 'New name' : 'Name in the cluster' }} <input #n class="field" [placeholder]="w.what === 'name' ? '' : 'made up when empty'" spellcheck="false" [value]="called()" (input)="called.set(n.value)" /></label>
          }
          @if (w.what === 'move') {
            <div class="form-line">
              <label class="narrow">From <select #a class="field" (change)="from.set(a.value); all()">
                @for (n of nodes(); track n.id) {
                  <option [value]="n.name" [disabled]="!n.slots" [selected]="n.name === from()">{{ n.name }}, {{ number(n.slots) }}</option>
                }
              </select></label>
              <label class="narrow">To <select #b class="field" (change)="to.set(b.value)">
                @for (n of nodes(); track n.id) {
                  <option [value]="n.name" [disabled]="n.name === from()" [selected]="n.name === to()">{{ n.name }}, {{ number(n.slots) }}</option>
                }
              </select></label>
            </div>
            <div class="form-line">
              <label class="narrow">First slot <input #x class="field num" inputmode="numeric" [value]="first()" (input)="first.set(x.value)" /></label>
              <label class="narrow">Last slot <input #y class="field num" inputmode="numeric" [value]="last()" (input)="last.set(y.value)" /></label>
            </div>
            <p><button type="button" class="link" (click)="half()">Half of them</button> &nbsp; <button type="button" class="link" (click)="all()">All of them</button></p>
          }
          @if (w.what === 'failover') {
            @if (isCopy()) {
              <p>This file is a live copy. It becomes the node, and can be written to from then on. The file that was the node until now leaves the cluster.</p>
              @if (allCopies().length > 1) {
                <label>Which live copy is this file? <select #c class="field" (change)="from.set(c.value)">
                  <option value="" [selected]="!from()">Choose</option>
                  @for (c of allCopies(); track c) {
                    <option [value]="c" [selected]="c === from()">{{ c }}</option>
                  }
                </select></label>
              }
              <label class="choice"><input type="checkbox" [checked]="force()" (change)="force.set(!force())" /> The node is gone and cannot be asked: what it had not passed on is lost</label>
            } @else {
              <p>A failover is asked at the live copy itself: only its computer can make it writable. Open the file of the live copy in this app, or on its server, and choose Cluster, Failover there.</p>
              @if (allCopies().length) {
                <p>Live copies: {{ allCopies().join(', ') }}.</p>
              }
            }
          }
          @if (wrong(); as x) {
            <p class="mid">{{ x }}</p>
          } @else {
            <p>{{ summary() }}</p>
            @if (sql(); as q) {
              <pre class="command"><v-sql [text]="q" /></pre>
            }
          }
          @if (problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" [disabled]="busy()" (click)="leave()">{{ w.what === 'failover' && !isCopy() ? 'Close' : 'Cancel' }}</button>
            @if (w.what !== 'failover' || isCopy()) {
              <button type="submit" class="button main" [disabled]="busy() || !!wrong()">{{ yes[w.what] }}</button>
            }
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class ClusterWindows {
  protected readonly cluster = inject(Cluster);
  protected readonly places = inject(Places);
  private readonly link = inject(Connection);
  protected readonly titles = TITLES;
  protected readonly yes: Readonly<Record<ClusterWindow, string>> = { files: 'Turn on', net: 'Turn on', add: 'Add', move: 'Move', copy: 'Add', failover: 'Take over', name: 'Change', place: 'Save' };
  protected readonly folder = signal('0:');
  protected readonly inside = signal<readonly string[]>([]);
  protected readonly path = signal('');
  protected readonly host = signal('');
  protected readonly print = signal('');
  protected readonly called = signal('');
  protected readonly from = signal('');
  protected readonly to = signal('');
  protected readonly first = signal('');
  protected readonly last = signal('');
  protected readonly force = signal(false);
  protected readonly busy = signal(false);
  protected readonly problem = signal<string | null>(null);

  private readonly known = computed(() => this.cluster.of(this.cluster.window()?.file ?? null));
  protected readonly mode = computed(() => this.known()?.map.mode ?? 'off');
  protected readonly nodes = computed(() => this.known()?.map.nodes ?? []);
  protected readonly isCopy = computed(() => this.nodes().length > 0 && !this.nodes().some((n) => n.mine));
  protected readonly allCopies = computed(() => this.nodes().flatMap((n) => n.copies.map((c) => c.name)));
  protected readonly number = count;
  /** Another file of this computer is meant. */
  protected readonly file = computed(() => this.mode() === 'files');
  protected readonly address = computed(() => {
    const w = this.cluster.window()?.what;
    return w === 'net' || (this.mode() === 'net' && (w === 'add' || w === 'copy'));
  });

  constructor() {
    effect(() => {
      const w = this.cluster.window();
      untracked(() => {
        for (const s of [this.path, this.host, this.print, this.called]) s.set('');
        this.problem.set(null);
        this.force.set(false);
        if (!w) return;
        if (!w.file.far) this.folder.set(this.places.beside(w.file));
        if (this.file()) void this.look();
        if (w.what === 'failover') this.from.set(this.allCopies().length === 1 ? this.allCopies()[0]! : '');
        if (w.what !== 'move') return;
        const from = this.nodes().find((n) => (w.node ? n.name === w.node : n.slots > 0));
        this.from.set(from?.name ?? '');
        this.to.set([...this.nodes()].filter((n) => n !== from).sort((a, b) => a.slots - b.slots)[0]?.name ?? '');
        this.half();
      });
    });
  }

  private async look(): Promise<void> {
    const at = Places.target(this.folder(), '');
    this.path.set('');
    try {
      const taken = new Set((this.known()?.places ?? []).filter((p) => p.folder === at.folder).map((p) => p.path));
      const all = await this.link.list(at.folder, at.path.replace(/\/$/, ''));
      this.inside.set(all.filter((e) => !e.folder && e.path.endsWith('.vcol') && !taken.has(e.path)).map((e) => e.path));
    } catch (e) {
      this.inside.set([]);
      this.problem.set(clusterMessage(e));
    }
  }

  protected choose(): void {
    this.places.choose(this.folder(), (p) => {
      this.folder.set(p);
      void this.look();
    });
  }

  private readonly source = computed(() => this.nodes().find((n) => n.name === this.from()));

  protected all(): void {
    const s = this.source()?.spans[0];
    this.first.set(s ? String(s[0]) : '');
    this.last.set(s ? String(s[1]) : '');
    if (this.to() === this.from()) this.to.set(this.nodes().find((n) => n.name !== this.from())?.name ?? '');
  }

  /** The upper half of its first run of slots. */
  protected half(): void {
    this.all();
    const s = this.source()?.spans[0];
    if (s && s[1] > s[0]) this.first.set(String(s[0] + Math.ceil((s[1] - s[0]) / 2)));
  }

  private readonly span = computed<Span>(() => [/^\d+$/.test(this.first().trim()) ? Number(this.first()) : NaN, /^\d+$/.test(this.last().trim()) ? Number(this.last()) : NaN]);

  /** What is still missing; null: it can be done. */
  protected readonly wrong = computed<string | null>(() => {
    const w = this.cluster.window();
    if (!w) return null;
    const names = this.nodes().flatMap((n) => [n.name, ...n.copies.map((c) => c.name)]);
    const called = this.called().trim();
    if (this.address()) {
      const p = addressProblem(this.host(), this.path(), this.print());
      if (p) return p;
    } else if (this.file() && ['add', 'copy', 'place'].includes(w.what) && !this.path()) return 'Choose the file.';
    if (w.what === 'name' || called) {
      const p = nodeNameProblem(called, names.filter((n) => n !== w.node));
      if (p) return p;
      if (called === w.node) return 'That is its name now.';
    }
    if (w.what === 'failover') return this.isCopy() && !this.from() ? 'Choose which one this file is.' : null;
    if (w.what !== 'move') return null;
    const [a, b] = this.span();
    if (!(a >= 0 && b < SLOTS && a <= b)) return `Slots go from 0 to ${SLOTS - 1}.`;
    if (!this.to() || this.to() === this.from()) return 'Choose another node to move them to.';
    const n = this.source();
    return n && sizeOf(within(n.spans, [a, b])) === b - a + 1 ? null : `${this.from()} does not have all of these slots. It has ${spansWord(n?.spans ?? [])}.`;
  });

  protected readonly summary = computed(() => {
    const w = this.cluster.window();
    if (w?.what === 'move') return `${plural(this.span()[1] - this.span()[0] + 1, 'slot')} and the keys in them go from ${this.from()} to ${this.to()}. Until it is done these keys can be read, but not changed.`;
    if (w?.what === 'add') return 'Afterwards you can move slots to it.';
    return '';
  });

  /** null: the service makes it, because the page knows no whole path. */
  protected readonly sql = computed<string | null>(() => {
    const w = this.cluster.window();
    if (!w || this.wrong()) return null;
    const at = this.address() ? text(addressOf(this.host(), this.path(), this.print())) : '';
    const name = this.called().trim() ? ` ${text(this.called().trim())}` : '';
    switch (w.what) {
      case 'files':
        return 'CLUSTER MODE files';
      case 'net':
        return `CLUSTER MODE net ${at}${name}`;
      case 'add':
        return this.file() ? null : `CLUSTER MEET ${at}${name}`;
      case 'copy':
        return this.file() ? null : `CLUSTER REPLICATE ${text(w.node!)} ${at}`;
      case 'move':
        return `CLUSTER MOVESLOTS '${this.span()[0]}-${this.span()[1]}' ${text(this.to())}`;
      case 'name':
        return `CLUSTER NAME ${text(w.node!)}${name}`;
      case 'failover':
        return this.isCopy() ? `CLUSTER FAILOVER${this.force() ? ' FORCE' : ''}${this.mode() === 'net' ? ` ${text(this.from())}` : ''}` : null;
      default:
        return null;
    }
  });

  protected leave(): void {
    if (!this.busy()) this.cluster.window.set(null);
  }

  protected async go(): Promise<void> {
    const w = this.cluster.window();
    if (!w || this.busy() || this.wrong()) return;
    const sql = this.sql();
    this.problem.set(null);
    if (w.what === 'move') {
      // it can take long: the page shows how far it is
      this.cluster.window.set(null);
      this.cluster.problem.set(null);
      try {
        await this.cluster.run(w.file, sql!, { words: `Slots ${spanWord(this.span())} are moving to ${this.to()}.`, nodes: [this.from(), this.to()] });
      } catch (e) {
        this.cluster.said.set(`The move was not finished: ${clusterMessage(e)}`);
      }
      return;
    }
    this.busy.set(true);
    try {
      if (sql) await this.cluster.run(w.file, sql);
      else await this.cluster.node(w.file, w.what === 'add' ? NODE.JOIN : w.what === 'copy' ? NODE.COPY : NODE.MOVED, { folder: Places.target(this.folder(), '').folder, path: this.path(), ...(w.node ? { node: w.node } : {}), name: this.called().trim() });
      this.busy.set(false);
      this.leave();
    } catch (e) {
      // what was typed may have an IP address in it: it is not repeated
      const said = clusterMessage(e);
      const typed = this.address() ? addressOf(this.host(), this.path(), this.print()) : '';
      const host = this.host().trim();
      this.problem.set(typed ? said.replaceAll(typed, 'this address').replaceAll(host, 'the computer').replaceAll(host.replace(/:\d+$/, ''), 'the computer') : said);
    } finally {
      this.busy.set(false);
    }
  }
}
