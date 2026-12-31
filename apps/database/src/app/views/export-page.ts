import { Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { count, plural } from '../data/format';
import { DUMPS, ExportDraft, ExportFormat, Exports } from '../state/exports';
import { Places, nameProblem } from '../state/places';
import { FAR } from '../state/servers';
import { Workspace } from '../state/workspace';
import { Connection, VcolError, messageOf } from '../wire/connection';

const KINDS: readonly (readonly [ExportFormat, string, string])[] = [
  ['csv', 'CSV', 'for spreadsheets and most programs'],
  ['jsonl', 'JSON lines', 'one object in each line'],
  ['xlsx', 'Excel', 'a file with one sheet for each table'],
  ['vcol', '.vcol', 'smaller, keeps all types'],
  ['dump', 'A dump', 'commands for another database'],
];

@Component({
  selector: 'v-export-page',
  host: { class: 'form-page' },
  template: `
    <h1>Export</h1>
    @if (d(); as d) {
      <p class="mid">From {{ d.file.name }}</p>
      @if (d.what() === 'query') {
        <h2>The result of</h2>
        <pre class="command" tabindex="0">{{ d.sql }}</pre>
        <small>It runs once more for this, so it gives the rows of now.</small>
      } @else {
        <fieldset class="into">
          <legend>What</legend>
          <label class="choice"><input type="radio" name="what" [checked]="d.what() === 'table'" [disabled]="!tables().length" (change)="d.what.set('table')" />One table</label>
          <label class="choice"><input type="radio" name="what" [checked]="d.what() === 'all'" (change)="whole(d)" />{{ databases().length > 1 && d.what() === 'all' && d.format() !== 'vcol' ? 'A whole database' : 'The whole file' }}</label>
        </fieldset>
        <div class="form-line">
          @if (d.what() === 'table') {
            <label>
              Table
              <select #table class="field" (change)="choose(d, table.value)">
                @for (t of tables(); track t) {
                  <option [value]="t" [selected]="t === d.table()">{{ t }}</option>
                }
              </select>
            </label>
          }
          @if (databases().length > 1 && !(d.what() === 'all' && d.format() === 'vcol')) {
            <label class="narrow">
              Database
              <select #db class="field" (change)="database(d, db.value)">
                @for (x of databases(); track x) {
                  <option [value]="x" [selected]="x === d.database()">{{ x }}</option>
                }
              </select>
            </label>
          }
        </div>
        @if (d.what() === 'table') {
          @if (columns().length) {
            <fieldset class="picks">
              <legend>Columns</legend>
              @for (c of columns(); track c) {
                <label class="code"><input type="checkbox" [checked]="!d.without().has(c)" (change)="tick(d, c)" />{{ c }}</label>
              }
            </fieldset>
          }
          <div class="form-line">
            <label class="wide">Only rows where<input #where class="field code" type="text" spellcheck="false" autocomplete="off" placeholder="amount > 2" [value]="d.where()" (input)="d.where.set(where.value)" /></label>
          </div>
          <small role="status" [class.bad-text]="wrong()">{{ wrong() ?? fits() }}</small>
        }
      }
      <fieldset class="kinds">
        <legend>Format</legend>
        @for (k of kinds; track k[0]) {
          <label class="radio"><input type="radio" name="format" [checked]="d.format() === k[0]" [disabled]="!may(d, k[0])" (change)="d.format.set(k[0])" /><b>{{ k[1] }}</b><span class="mid">{{ k[0] === 'vcol' && d.what() === 'all' ? 'the whole file, with all databases' : k[2] }}</span></label>
        }
      </fieldset>
      @if (d.format() === 'dump') {
        <div class="form-line">
          <label class="narrow">
            For
            <select #dump class="field" (change)="d.dump.set(dump.value)">
              @for (x of dumps; track x[0]) {
                <option [value]="x[0]" [selected]="x[0] === d.dump()">{{ x[1] }}</option>
              }
            </select>
          </label>
        </div>
      }
      @if (d.format() === 'csv') {
        <p><label class="choice"><input #escape type="checkbox" [checked]="d.escape()" (change)="d.escape.set(escape.checked)" /><b>Safe for spreadsheets</b></label></p>
        <small>A text that a spreadsheet would run as a formula gets a ' in front.</small>
      }
      <div class="form-line">
        <label>Save as<input #name class="field" type="text" spellcheck="false" autocomplete="off" [value]="d.called()" (input)="d.stem.set(name.value)" /></label>
        <div class="file-field">
          <span>Folder</span>
          <span class="file-row">
            <span class="field file-name" [title]="places.nameOf(d.place())">{{ places.nameOf(d.place()) }}</span>
            <button type="button" class="button" aria-label="Choose a folder" [disabled]="!link.ready()" (click)="places.choose(d.place(), d.place.set.bind(d.place), d.file.far ? d.file.folder - FAR : false)">Choose</button>
          </span>
        </div>
      </div>
      <small>{{ badName() ?? 'Makes ' + d.path() + (d.file.far ? (d.place().startsWith(d.file.folder + ':') ? ' on ' + d.file.folderName : ' on this computer') : '') + '. ' + (d.format() === 'vcol' ? 'A .vcol file that is there already is never replaced.' : 'If the file is there already, you are asked first.') }}</small>
      @if (d.problem(); as p) {
        <p class="bad-text" role="alert">{{ p }}</p>
      }
      <div class="form-foot">
        <button type="button" class="button main" [disabled]="!ready()" (click)="exports.start(d)">{{ button() }}</button>
        <button type="button" class="button" (click)="work.home()">Cancel</button>
      </div>
    }
  `,
})
export class ExportPage {
  protected readonly exports = inject(Exports);
  protected readonly work = inject(Workspace);
  protected readonly places = inject(Places);
  protected readonly link = inject(Connection);
  protected readonly FAR = FAR;
  protected readonly kinds = KINDS;
  protected readonly dumps = DUMPS;
  protected readonly d = this.exports.now;
  protected readonly rows = signal<number | null>(null);
  protected readonly wrong = signal<string | null>(null);

  protected readonly databases = computed(() => (this.d()?.file.databases() ?? []).map((x) => x.name));
  private readonly here = computed(() => this.d()?.file.contents().get(this.d()!.database()));
  protected readonly tables = computed(() => [...(this.here()?.tables.map((t) => t.name) ?? []), ...(this.here()?.views ?? [])]);
  protected readonly columns = computed(() => this.d()?.file.table(this.d()!.database(), this.d()!.table())?.columns.map((c) => c.name) ?? []);
  protected readonly badName = computed(() => nameProblem(this.d()?.called().trim() ?? ''));
  protected readonly fits = computed(() => {
    const d = this.d();
    const all = d?.file.table(d.database(), d.table())?.rows;
    const n = this.rows();
    if (!d?.where().trim() || n === null) return `Empty: all rows.${all === undefined ? '' : ` Now ${plural(all, 'row')} ${all === 1 ? 'is' : 'are'} in the table.`}`;
    return `${all === undefined ? plural(n, 'row') : `${count(n)} of ${plural(all, 'row')}`} ${n === 1 ? 'fits' : 'fit'}.`;
  });
  protected readonly ready = computed(() => {
    const d = this.d();
    return !!d && this.work.files.up(d.file) && !!d.called().trim() && !this.badName() && !this.wrong() && (d.what() !== 'table' || (!!d.table() && d.columns()?.length !== 0));
  });
  protected readonly button = computed(() => {
    const d = this.d();
    const n = d?.what() === 'table' ? (d.where().trim() ? this.rows() : (d.file.table(d.database(), d.table())?.rows ?? this.rows())) : d?.what() === 'query' ? this.rows() : null;
    return n === null ? 'Export' : `Export ${plural(n, 'row')}`;
  });

  constructor() {
    // counted a moment after the last key
    effect((over) => {
      const d = this.d();
      if (!d || d.what() === 'all' || !this.work.files.up(d.file)) return;
      const typed = d.where().trim();
      d.table();
      d.database();
      const stop = new AbortController();
      untracked(() => {
        this.rows.set(null);
        this.wrong.set(null);
      });
      const view = d.what() === 'table' && !d.file.table(d.database(), d.table());
      if (!typed && !view && d.what() === 'table') return;
      const timer = setTimeout(() => {
        this.exports.count(d, stop.signal).then(
          (n) => this.rows.set(n),
          (e: unknown) => {
            // a command that cannot stand inside another one may still be exported
            if (d.what() === 'table' && !(e instanceof VcolError && e.quiet)) this.wrong.set(messageOf(e));
          },
        );
      }, 300);
      over(() => {
        clearTimeout(timer);
        stop.abort();
      });
    });
  }

  protected may(d: ExportDraft, f: ExportFormat): boolean {
    return d.what() !== 'all' || (f !== 'csv' && f !== 'jsonl');
  }

  protected whole(d: ExportDraft): void {
    d.what.set('all');
    if (!this.may(d, d.format())) d.format.set('vcol');
  }

  protected choose(d: ExportDraft, table: string): void {
    d.table.set(table);
    d.without.set(new Set());
    d.where.set('');
  }

  protected async database(d: ExportDraft, name: string): Promise<void> {
    d.database.set(name);
    if (!d.file.contents().has(name)) await this.work.files.loadDatabase(d.file, name).catch(() => undefined);
    this.choose(d, this.tables()[0] ?? '');
    if (!d.table()) this.whole(d);
  }

  protected tick(d: ExportDraft, c: string): void {
    d.without.update((all) => {
      const now = new Set(all);
      if (!now.delete(c)) now.add(c);
      return now;
    });
  }
}
