import { Component, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { count, plural, when } from '../data/format';
import {
  EVERYTHING, HISTORY_DAYS, HISTORY_KINDS, Happening, HistoryFilter, Piece, begins, columnNames, hostText, pieces, placeText, rowsText, tablesOf, timeOf, touched, versionOf, what, whoText,
} from '../data/history';
import type { OpenFile } from '../state/files';
import { History, STEP } from '../state/history';
import { Servers } from '../state/servers';
import { Workspace } from '../state/workspace';
import { VcolError, messageOf } from '../wire/connection';

const MOST = 65_536;

/** What was done to a file: who, when, what; never the old values. */
@Component({
  selector: 'v-history-page',
  host: { class: 'history-page' },
  template: `
    @if (!known()) {
      <div class="message"><p role="status">Looking</p></div>
    } @else if (known()?.problem; as p) {
      <div class="message">
        <h1>The history of {{ file().name }} cannot be shown</h1>
        <p>{{ p }}</p>
      </div>
    } @else if (!state()?.exists) {
      <div class="history-off">
        <h1>History of {{ file().name }} is off</h1>
        <p>Turn it on to see later who changed what, when and from which computer.</p>
        <dl class="facts">
          <div><dt>Kept</dt><dd>time, person, computer, kind of change, table, rows and columns</dd></div>
          <div><dt>Not kept</dt><dd>old and new values, the text of commands, IP addresses</dd></div>
          <div><dt>Where</dt><dd>in a file of its own, {{ file().name }}.hist, beside {{ file().name }}</dd></div>
          <div><dt>Since when</dt><dd>from the moment you turn it on, nothing before that</dd></div>
        </dl>
        @if (file().far) {
          <p>It can only be turned on on the computer where the file is:</p>
          <pre class="command" tabindex="0">vcol history {{ base() }} on</pre>
        } @else {
          <label class="history-most">
            Keep at most
            <span><input #most class="field num" type="text" inputmode="numeric" autocomplete="off" [value]="limit()" (input)="limit.set(most.value)" /> changes</span>
          </label>
          <small [class.bad-text]="wrong()">{{ wrong() ?? 'When it is full, the oldest go.' }}</small>
          <p>If you copy or back up {{ file().name }}, take {{ file().name }}.hist along yourself. When you rename or delete it with Vcol, the history goes along.</p>
          @if (problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="form-foot">
            <button type="button" class="button main" [disabled]="busy() || !!wrong() || !work.files.up(file())" (click)="turn(true)">Turn on</button>
            <button type="button" class="button" (click)="work.home()">Not now</button>
          </div>
        }
      </div>
    } @else {
      <div class="history-head">
        <div>
          <h1>History of {{ file().name }}</h1>
          <p class="mid">{{ about() }}</p>
        </div>
        @if (!file().far) {
          <button type="button" class="button" [disabled]="busy() || !work.files.up(file())" (click)="turn(!state()?.on)">{{ state()?.on ? 'Turn off' : 'Turn on' }}</button>
        }
      </div>
      <div class="history-choice" role="group" aria-label="Which changes">
        <select #table class="field" aria-label="Table" (change)="choose({ table: table.value })">
          <option value="" [selected]="!by().table">all tables</option>
          @for (t of tables(); track t) {
            <option [value]="t" [selected]="t === by().table">{{ t }}</option>
          }
        </select>
        <select #kind class="field" aria-label="Kind of change" (change)="choose({ kind: kind.value })">
          @for (k of kinds; track k[0]) {
            <option [value]="k[0]" [selected]="k[0] === by().kind">{{ k[1] }}</option>
          }
        </select>
        <select #who class="field" aria-label="Person" (change)="choose({ who: who.value })">
          <option value="" [selected]="!by().who">everybody</option>
          @for (w of people(); track w) {
            <option [value]="w" [selected]="w === by().who">{{ person(w) }}</option>
          }
        </select>
        <select #days class="field" aria-label="Time" (change)="choose({ days: +days.value })">
          @for (d of times; track d[0]) {
            <option [value]="d[0]" [selected]="d[0] === by().days">{{ d[1] }}</option>
          }
        </select>
      </div>
      @if (problem(); as p) {
        <p class="bad-text history-problem" role="alert">{{ p }}</p>
      }
      <div class="history-list" tabindex="-1">
        @if (entries().length) {
          <table class="lines chooses">
            <thead><tr><th>When</th><th>What</th><th>Table</th><th>What it touched</th><th>Who</th><th>Computer</th><th>How</th><th><span class="unseen">Go back</span></th></tr></thead>
            <tbody>
              @for (h of entries(); track key(h)) {
                <tr tabindex="0" [class.chosen]="key(h) === chosen()" [attr.aria-selected]="key(h) === chosen()" (click)="chosen.set(key(h))" (keydown.enter)="chosen.set(key(h))">
                  <td [title]="exact(h)">{{ time(h) }}</td>
                  <td>{{ begins(h) ? '' : what(h.ops) }}</td>
                  <td class="table-name">{{ names(h) }}</td>
                  <td>{{ touched(h) }}</td>
                  <td>{{ person(h.who) }}</td>
                  <td>{{ host(h.host) }}</td>
                  <td class="mid">{{ h.how }}</td>
                  <td class="history-back">
                    @if (mayBack(h)) {
                      <button type="button" class="link" [disabled]="!work.files.up(file())" (click)="$event.stopPropagation(); history.back(file(), h)" (keydown.enter)="$event.stopPropagation()">Go back to before this</button>
                    }
                  </td>
                </tr>
              }
            </tbody>
          </table>
          @if (more()) {
            <p class="lines-note"><button type="button" class="button" [disabled]="loading()" (click)="older()">Show older</button></p>
          }
        } @else {
          <p class="lines-note" role="status">{{ loading() ? 'Looking' : any() ? 'No change fits.' : 'Nothing was changed yet.' }}</p>
        }
      </div>
      @if (now(); as h) {
        <section class="history-pieces" aria-label="What it touched">
          <h2>What it touched</h2>
          <p class="mid">{{ time(h) }}{{ h.who ? ', by ' + person(h.who) : '' }}</p>
          @if (parts(h).length) {
            <table class="lines">
              <thead><tr><th>Table</th><th>What</th><th>Rows</th><th>Columns</th><th>Place in {{ file().name }}</th></tr></thead>
              <tbody>
                @for (c of parts(h).slice(0, 200); track $index) {
                  <tr><td class="table-name">{{ c.table }}{{ c.part ? ', partition ' + c.part : '' }}</td><td>{{ what(c.ops) }}</td><td>{{ rows(c) }}</td><td class="code">{{ columns(c) }}</td><td class="mid">{{ place(c) }}</td></tr>
                }
              </tbody>
            </table>
            @if (parts(h).length > 200) {
              <p class="lines-note">and {{ number(parts(h).length - 200) }} more</p>
            }
          } @else {
            <p class="lines-note">{{ touched(h) || 'No table was touched.' }}</p>
          }
        </section>
      }
      <p class="history-note">The history says what was changed, not the old values. {{ canBack() }}</p>
    }
  `,
})
export class HistoryPage {
  readonly file = input.required<OpenFile>();
  protected readonly work = inject(Workspace);
  protected readonly history = inject(History);
  private readonly servers = inject(Servers);

  protected readonly kinds = HISTORY_KINDS;
  protected readonly times = HISTORY_DAYS;
  protected readonly by = signal<HistoryFilter>(EVERYTHING);
  protected readonly entries = signal<readonly Happening[]>([]);
  protected readonly more = signal(false);
  protected readonly loading = signal(false);
  protected readonly busy = signal(false);
  protected readonly problem = signal<string | null>(null);
  protected readonly chosen = signal<string | null>(null);
  protected readonly limit = signal(count(MOST));
  private readonly most = signal(STEP);
  /** The versions that are still there, by database and table. */
  private readonly versions = signal<ReadonlyMap<string, ReadonlySet<number>>>(new Map());
  private readonly met = signal<ReadonlySet<string>>(new Set());
  private readonly tablesMet = signal<ReadonlySet<string>>(new Set());
  private round = 0;
  private shown = '';

  protected readonly known = computed(() => this.history.of(this.file()));
  protected readonly state = computed(() => this.known()?.state ?? null);
  protected readonly any = computed(() => this.by() !== EVERYTHING);
  protected readonly now = computed(() => this.entries().find((h) => this.key(h) === this.chosen()) ?? null);
  protected readonly base = computed(() => this.file().name);
  protected readonly people = computed(() => [...this.met()].sort());
  protected readonly tables = computed(() => [...new Set([...this.tablesMet(), ...[...this.file().contents().values()].flatMap((c) => c.tables.map((t) => t.name))])].sort());

  protected readonly wrong = computed(() => {
    const n = this.typed();
    return Number.isSafeInteger(n) && n >= 2 ? null : 'A whole number is needed, 2 or more.';
  });
  private readonly typed = computed(() => (/^[\d\s,.']+$/.test(this.limit()) ? Number(this.limit().replace(/\D/g, '')) : NaN));

  protected readonly about = computed(() => {
    const s = this.state();
    if (!s) return '';
    const held = `${plural(s.held ?? 0, 'entry', 'entries')}${s.first ? ` since ${when(s.first)}` : ''}. `;
    if (!s.on) return `${held}It is off: what is done now is not written down.`;
    return held + (s.most ? `At most ${count(s.most)} are kept, then the oldest go.` : 'All of them are kept.');
  });

  protected readonly canBack = computed(() => {
    const why = this.work.files.reading(this.file());
    if (why) return why;
    return this.entries().some((h) => this.mayBack(h))
      ? `"Go back to before this" is there only while the version is still kept in ${this.file().name}.`
      : 'Nobody can go back here: no change in this list kept a version. A command does that when it ends with KEEP VERSION; saving rows in this app does it when Settings, "This file", says so.';
  });

  constructor() {
    effect(() => {
      const f = this.file();
      this.history.moved();
      const by = this.by();
      const most = this.most();
      const there = this.state()?.exists;
      untracked(() => {
        if (this.shown !== f.key) this.begin(f);
        if (there && f.no()) void this.load(f, by, most);
      });
    });
  }

  private begin(f: OpenFile): void {
    this.shown = f.key;
    this.by.set(EVERYTHING);
    this.most.set(STEP);
    this.entries.set([]);
    this.more.set(false);
    this.chosen.set(null);
    this.problem.set(null);
    this.versions.set(new Map());
    this.met.set(new Set());
    this.tablesMet.set(new Set());
  }

  private async load(f: OpenFile, by: HistoryFilter, most: number): Promise<void> {
    const round = ++this.round;
    this.loading.set(true);
    try {
      const a = await this.history.list(f, by, most);
      const some = new Map<string, readonly [string, string]>();
      for (const h of a.entries) {
        const v = versionOf(h);
        if (v) some.set(JSON.stringify([v.database, v.table]), [v.database, v.table]);
      }
      // a table that is gone, or that this person may not read, has none
      const found = await Promise.all([...some].map(async ([k, [d, t]]) => [k, await this.history.versions(f, d, t).catch(() => new Set<number>())] as const));
      if (round !== this.round) return;
      this.entries.set(a.entries);
      this.more.set(a.more);
      this.versions.set(new Map(found));
      this.met.update((m) => new Set([...m, ...a.entries.map((h) => h.who).filter((w): w is string => !!w)]));
      this.tablesMet.update((m) => new Set([...m, ...a.entries.flatMap(tablesOf)]));
      this.problem.set(null);
    } catch (e) {
      if (round === this.round && !(e instanceof VcolError && e.quiet)) this.problem.set(messageOf(e));
    } finally {
      if (round === this.round) this.loading.set(false);
    }
  }

  protected choose(more: Partial<HistoryFilter>): void {
    this.most.set(STEP);
    const by = { ...this.by(), ...more };
    this.by.set(by.table || by.kind || by.who || by.days ? by : EVERYTHING);
  }

  protected older(): void {
    this.most.update((n) => n + STEP);
  }

  protected async turn(on: boolean): Promise<void> {
    this.busy.set(true);
    this.problem.set(null);
    try {
      await this.history.turn(this.file(), on, on && !this.state()?.exists ? this.typed() : undefined);
    } catch (e) {
      this.problem.set(messageOf(e));
    } finally {
      this.busy.set(false);
    }
  }

  protected mayBack(h: Happening): boolean {
    const v = versionOf(h);
    return !!v && !this.work.files.reading(this.file()) && !!this.versions().get(JSON.stringify([v.database, v.table]))?.has(v.version);
  }

  /** The numbers begin again when the history is full, so the time belongs to it. */
  protected readonly key = (h: Happening): string => `${h.idx} ${h.at}`;
  protected readonly what = what;
  protected readonly begins = begins;
  protected readonly touched = touched;
  protected readonly parts = (h: Happening): readonly Piece[] => (begins(h) ? [] : pieces(h).filter((c) => c.table));
  protected readonly host = hostText;
  protected readonly number = count;
  protected readonly place = placeText;
  protected readonly names = (h: Happening): string => {
    const all = tablesOf(h);
    return begins(h) || all.length > 2 ? '' : all.join(', ');
  };
  protected readonly person = (who: string | null): string => whoText(who, this.servers.keys());
  protected readonly rows = (c: Piece): string => rowsText(c.rows);
  protected readonly columns = (c: Piece): string => columnNames(c.columns).join(', ');
  protected readonly time = (h: Happening): string => {
    const at = timeOf(h);
    const day = when(at);
    return day.includes(':') ? day : `${day}, ${CLOCK.format(at)}`;
  };
  protected readonly exact = (h: Happening): string => EXACT.format(timeOf(h));
}

const CLOCK = new Intl.DateTimeFormat('en-GB', { hour: '2-digit', minute: '2-digit' });
const EXACT = new Intl.DateTimeFormat('en-GB', { dateStyle: 'full', timeStyle: 'medium' });
