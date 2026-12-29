import { Component, computed, inject } from '@angular/core';
import { count, plural, size } from '../data/format';
import { typeOf } from '../data/schema';
import { FORMATS, Found, FoundColumn, FoundTable, ImportDraft, Imports } from '../state/imports';
import { rowOf, whyOf } from '../state/jobs';
import { Workspace } from '../state/workspace';
import { Sql } from '../ui/sql';
import { Connection } from '../wire/connection';

const word = (v: unknown): string => (v === null || v === undefined ? '' : typeof v === 'string' ? v : JSON.stringify(v));

/** What a dump has that a table here cannot have, one line each. */
function lost(report: Found['report']): string[] {
  const words = (v: unknown): string => (v && typeof v === 'object' ? Object.values(v).map(word).filter(Boolean).join(', ') : word(v));
  return (report?.tables ?? []).flatMap((t) => [...(t.not_carried_over ?? []), ...(t.changed ?? [])].map((x) => `${t.table}: ${words(x)}`));
}

@Component({
  selector: 'v-import-page',
  imports: [Sql],
  host: { class: 'form-page', '(dragover)': 'over($event)', '(drop)': 'drop($event)' },
  template: `
    <h1>Import</h1>
    @if (d(); as d) {
      <p class="mid">Into {{ d.file.name }}. The file you choose is only read.</p>
      <div class="form-line">
        <div class="file-field">
          <span id="import-file">File</span>
          <span class="file-row">
            <span class="field file-name" [class.mid]="!d.source()">{{ d.source()?.name ?? 'Choose a file, or drop it here' }}</span>
            <button type="button" class="button" [disabled]="d.running() || !link.ready()" (click)="pick.click()">Choose</button>
          </span>
          <input #pick class="unseen" type="file" tabindex="-1" aria-labelledby="import-file" (change)="chosen(d, pick)" />
        </div>
        <label class="narrow">
          Format
          <select #format class="field" [disabled]="!d.source() || d.running()" (change)="d.format.set(format.value); again(d)">
            @if (!d.format()) {
              <option value="" selected></option>
            }
            @if (d.format() === 'dump') {
              <option value="dump" selected>Dump</option>
            }
            @for (f of formats; track f[0]) {
              <option [value]="f[0]" [selected]="f[0] === d.format()">{{ f[1] }}</option>
            }
          </select>
        </label>
        @if (sheets().length > 1) {
          <label class="narrow">
            Sheet
            <select #sheet class="field" [disabled]="d.running()" (change)="d.sheet.set(sheet.value); again(d)">
              @for (s of sheets(); track s) {
                <option [value]="s" [selected]="s === d.sheet()">{{ s }}</option>
              }
            </select>
          </label>
        }
      </div>
      <small role="status">{{ d.busy() ?? foundWords() }}</small>
      @if (d.format() === 'xlsx' && d.source()) {
        <label class="choice"><input #names type="checkbox" [checked]="d.names()" (change)="d.names.set(names.checked); again(d)" />The first row holds the names of the columns</label>
      }

      @if (d.found(); as found) {
        @if (d.dump()) {
          <div class="form-line">
            <label>New tables in the database<input #db class="field" type="text" spellcheck="false" autocomplete="off" [value]="d.name()" (input)="d.name.set(db.value)" /></label>
          </div>
          <small>A dump brings its own tables, so they go into a database of their own.</small>
          <h2>Tables</h2>
          <div class="wide-lines">
            <table class="lines">
              <thead><tr><th>Table</th><th>Rows</th><th>Columns</th><th>Links</th></tr></thead>
              <tbody>
                @for (t of dumped(); track $index) {
                  <tr><td class="code">{{ t.name }}</td><td class="code">{{ rows(t.rows) }}</td><td class="code mid">{{ columnsOf(t) }}</td><td>{{ linksOf(t) }}</td></tr>
                }
              </tbody>
            </table>
          </div>
          @if (left().length) {
            <h2>Different in the tables <span class="mid">{{ left().length }}</span></h2>
            <ul class="left-list">
              @for (l of left(); track $index) {
                <li class="code">{{ l }}</li>
              }
            </ul>
          }
          @if (found.report?.other_statements; as n) {
            <h2>Cannot be taken over <span class="mid">{{ n === 1 ? '1 command' : n + ' commands' }}</span></h2>
            @if (found.other) {
              <pre class="command left-list" tabindex="0"><v-sql [text]="found.other" /></pre>
            }
            <p>They are kept beside the file in {{ d.file.name }}.import, so you can write them anew. None of them is run.</p>
          }
          <p><label class="choice"><input #strict type="checkbox" [checked]="d.strict()" (change)="d.strict.set(strict.checked)" />Stop when something cannot be taken over</label></p>
        } @else {
          <fieldset class="into">
            <legend>Into</legend>
            <label class="choice"><input type="radio" name="into" [checked]="d.into() === 'new'" (change)="into(d, 'new')" />A new table</label>
            <label class="choice"><input type="radio" name="into" [checked]="d.into() === 'add'" [disabled]="!tables().length" (change)="into(d, 'add')" />Add to a table</label>
          </fieldset>
          <div class="form-line">
            @if (d.into() === 'new') {
              <label>Name<input #name class="field" type="text" spellcheck="false" autocomplete="off" [value]="d.name()" (input)="d.name.set(name.value)" /></label>
            } @else {
              <label>
                Table
                <select #table class="field" (change)="d.table.set(table.value); imports.match(d)">
                  @for (t of tables(); track t) {
                    <option [value]="t" [selected]="t === d.table()">{{ t }}</option>
                  }
                </select>
              </label>
            }
            @if (databases().length > 1) {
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
          @if (d.into() === 'add' && d.key(); as key) {
            <p><label class="choice"><input #replace type="checkbox" [checked]="d.replace()" (change)="d.replace.set(replace.checked)" />Rows with the same {{ key }} replace the old ones</label></p>
          }
          <h2>Columns</h2>
          <div class="wide-lines">
            <table class="lines ways">
              <thead><tr><th>In the file</th><th>First value</th><th>Type</th><th>Goes into</th></tr></thead>
              <tbody>
                @for (c of found.columns ?? []; track c.name; let k = $index) {
                  <tr>
                    <td class="code">{{ c.name }}</td>
                    <td class="code first-value" [class.num]="isNumber(c)">{{ first(c) }}</td>
                    <td class="code mid">{{ type(c) }}</td>
                    <td>
                      <span class="way">
                        @if (d.into() === 'new') {
                          <input type="checkbox" [checked]="!!d.ways()[k]?.to" [attr.aria-label]="'Import ' + c.name" (change)="way(d, k, d.ways()[k]?.to ? '' : c.name)" />
                          @if (d.ways()[k]?.to) {
                            <input #to class="field" type="text" spellcheck="false" autocomplete="off" [attr.aria-label]="'Name for ' + c.name" [value]="d.ways()[k]?.to" (change)="way(d, k, to.value.trim())" />
                          } @else {
                            <span class="mid">not imported</span>
                          }
                        } @else {
                          <select #to class="field" [attr.aria-label]="c.name + ' goes into'" (change)="way(d, k, to.value)">
                            <option value="" [selected]="!d.ways()[k]?.to">not imported</option>
                            @for (n of columns(); track n) {
                              <option [value]="n" [selected]="n === d.ways()[k]?.to">{{ n }}</option>
                            }
                          </select>
                          @if (!d.ways()[k]?.to && !columns().includes(c.name)) {
                            <span class="warn-text">{{ d.table() }} has no such column</span>
                          }
                        }
                      </span>
                    </td>
                  </tr>
                }
              </tbody>
            </table>
          </div>
          <p>If one row does not fit, nothing is added, and you see which row it is.</p>
        }
      }
      @if (d.problem(); as p) {
        <div class="import-problem" role="alert">
          <p class="bad-text">{{ p }}</p>
          @if (d.faults().length) {
            <ul>
              @for (f of d.faults().slice(0, 20); track $index) {
                <li><b>{{ rowOf(f) }}</b> {{ why(f) }}</li>
              }
            </ul>
          }
        </div>
      }
      @if (twice(); as t) {
        <p class="warn-text">Two columns go into {{ t }}.</p>
      }
      <div class="form-foot">
        <button type="button" class="button main" [disabled]="!ready()" (click)="imports.start(d)">{{ button() }}</button>
        <button type="button" class="button" (click)="imports.cancel()">Cancel</button>
      </div>
    }
  `,
})
export class ImportPage {
  protected readonly imports = inject(Imports);
  protected readonly link = inject(Connection);
  private readonly work = inject(Workspace);
  protected readonly formats = FORMATS;
  protected readonly rows = count;
  protected readonly d = this.imports.now;

  protected readonly databases = computed(() => (this.d()?.file.databases() ?? []).map((x) => x.name));
  protected readonly tables = computed(() => (this.d()?.file.contents().get(this.d()!.database())?.tables ?? []).filter((t) => !t.read_only).map((t) => t.name));
  protected readonly columns = computed(() => this.d()?.target()?.columns.map((c) => c.name) ?? []);
  protected readonly dumped = computed<readonly FoundTable[]>(() => this.d()?.found()?.databases?.flatMap((x) => x.tables) ?? []);
  protected readonly left = computed(() => lost(this.d()?.found()?.report));
  protected readonly sheets = computed(() => (this.d()?.found()?.sheets ?? []).map((s) => (typeof s === 'string' ? s : s.name)));
  protected readonly foundWords = computed(() => {
    const d = this.d();
    const f = d?.found();
    if (!f) return 'CSV, JSON lines, Excel, or a dump of another database.';
    const from = d?.source() ? `${size(d.source()!.size)}. ` : '';
    if (f.format === 'dump') return `${from}${plural(this.dumped().length, 'table')} found.`;
    return `${from}${plural(f.rows ?? 0, 'row')} found.${f.errors ? ` ${plural(f.errors, 'cell')} with an error in it ${f.errors === 1 ? 'is' : 'are'} empty.` : ''}`;
  });
  protected readonly twice = computed(() => {
    const to = this.d()?.dump() ? [] : (this.d()?.ways().map((w) => w.to).filter(Boolean) ?? []);
    return to.find((t, k) => to.indexOf(t) !== k) ?? null;
  });
  protected readonly ready = computed(() => {
    const d = this.d();
    if (!d?.found() || d.busy() || d.running() || !this.link.ready() || this.twice()) return false;
    if (d.dump()) return !!d.name().trim() && this.dumped().length > 0;
    return d.ways().some((w) => w.to) && (d.into() === 'new' ? !!d.name().trim() : !!d.target());
  });
  protected readonly button = computed(() => {
    const f = this.d()?.found();
    if (this.d()?.running()) return 'Importing';
    return !f ? 'Import' : f.format === 'dump' ? `Import ${plural(this.dumped().length, 'table')}` : `Import ${plural(f.rows ?? 0, 'row')}`;
  });

  protected readonly type = (c: FoundColumn): string => typeOf(c);
  protected readonly isNumber = (c: FoundColumn): boolean => typeof c.first === 'number';
  protected readonly first = (c: FoundColumn): string => word(c.first);
  protected readonly columnsOf = (t: FoundTable): string => t.columns.map((c) => c.name).join(', ');
  protected readonly linksOf = (t: FoundTable): string =>
    (t.rules?.foreign ?? []).map((f) => `${f.columns.join(', ')} to ${typeof f.table === 'string' ? f.table : (this.dumped().find((x) => (x as { number?: number }).number === f.table)?.name ?? 'another table')}`).join('; ');

  protected readonly rowOf = rowOf;
  protected readonly why = whyOf;

  protected chosen(d: ImportDraft, pick: HTMLInputElement): void {
    const f = pick.files?.[0];
    pick.value = ''; // the same file again is a new choice
    if (f) void this.imports.choose(d, f);
  }

  protected again(d: ImportDraft): void {
    void this.imports.look(d);
  }

  protected into(d: ImportDraft, into: 'new' | 'add'): void {
    d.into.set(into);
    if (into === 'add' && !d.target()) {
      const t = this.work.tab();
      d.table.set(t && t.file === d.file && t.database === d.database() && this.tables().includes(t.name) ? t.name : (this.tables()[0] ?? ''));
    }
    this.imports.match(d);
  }

  protected async database(d: ImportDraft, name: string): Promise<void> {
    d.database.set(name);
    if (!d.file.contents().has(name)) await this.work.files.loadDatabase(d.file, name).catch(() => undefined);
    if (d.into() === 'add') d.table.set(this.tables()[0] ?? '');
    if (!this.tables().length) d.into.set('new');
    this.imports.match(d);
  }

  protected way(d: ImportDraft, k: number, to: string): void {
    d.ways.update((all) => all.map((w, n) => (n === k ? { ...w, to } : w)));
  }

  protected over(e: DragEvent): void {
    if (e.dataTransfer?.types.includes('Files')) e.preventDefault();
  }

  protected drop(e: DragEvent): void {
    const f = e.dataTransfer?.files[0];
    if (!f) return;
    e.preventDefault();
    const d = this.d();
    if (d && !d.running() && this.link.ready()) void this.imports.choose(d, f);
  }
}
