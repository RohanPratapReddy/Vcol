import { Component, computed, inject, input } from '@angular/core';
import { count, plural, size } from '../../common/data';
import { Shell } from '../../common/frame/shell';
import { Icon } from '../../common/ui/icon';
import { Col, List } from '../../common/ui/list';
import { nameOf } from '../../common/wire/link';
import { Obj, Table } from '../model';
import type { DatasetUse } from '../spreadsheet';
import { shown } from '../values';

/** Before a file is open. */
@Component({
  selector: 'd-start',
  imports: [Icon],
  template: `
    <div class="body">
      <div class="head"><h1>Datasets</h1><span class="mut">tables, sheets and pages in one file</span></div>
      <div class="choices3">
        <button type="button" class="box pad" (click)="u().choose()"><v-icon name="open" /><h2>Open a dataset</h2><span class="mut">a .vcol file with tables</span></button>
        <button type="button" class="box pad" (click)="u().import()"><v-icon name="import" /><h2>Import</h2><span class="mut">spreadsheet, CSV, JSON lines, Parquet</span></button>
        <button type="button" class="box pad" (click)="u().paste('')"><v-icon name="grid" /><h2>Make a table</h2><span class="mut">paste rows, or name the columns and type</span></button>
      </div>
      @if (u().known().length) {
        <h2 class="gap">Last changed</h2>
        <div class="rows gap">
          @for (k of u().known(); track k.place.path) {
            <button type="button" class="row" (click)="open(k.place)"><v-icon name="tab" /><span class="val cut">{{ name(k.place.path) }}</span><span class="small">{{ size(k.size) }}</span></button>
          }
        </div>
      }
    </div>
  `,
})
export class StartData {
  readonly u = input.required<DatasetUse>();
  private readonly shell = inject(Shell);
  protected readonly name = nameOf;
  protected readonly size = size;
  protected open(p: Parameters<DatasetUse['openFile']>[0]): void {
    void this.shell.try(() => this.u().openFile(p));
  }
}

/** The first page of a dataset: what is in it. */
@Component({
  selector: 'd-home',
  imports: [List, Icon],
  host: { '(paste)': 'pasted($event)', '(dragover)': '$event.preventDefault()', '(drop)': 'dropped($event)' },
  template: `
    @let d = u().d()!;
    @if (!d.tables().length) {
      <div class="center">
        <h1>An empty dataset</h1>
        <p>Drop a file, paste rows, or make a table.</p>
        <div class="choices3 wide">
          <button type="button" class="box pad" (click)="u().import()"><h2>Drop a file</h2><span class="mut">spreadsheet, CSV, JSON lines, Parquet</span></button>
          <button type="button" class="box pad" (click)="fromClipboard()"><h2>Paste rows</h2><span class="mut">from any program, with or without names</span></button>
          <button type="button" class="box pad" (click)="u().paste('')"><h2>Make a table</h2><span class="mut">name the columns, then type</span></button>
        </div>
      </div>
    } @else {
      <div class="body" tabindex="-1">
        <div class="head">
          <div><h1>{{ title() }}</h1><span class="mut">{{ about() }}</span></div>
          <span class="end"><button type="button" class="btn" (click)="u().import()">Import</button><button type="button" class="btn main" (click)="u().newPage()">New page</button></span>
        </div>
        <section class="block"><h2>Tables</h2><v-list name="Tables" whole [rows]="d.tables()" [cols]="tables()" (opened)="u().table($event.name)" (menu)="shell.menu($event.event, u().tableMenu($event.row.name))" /></section>
        @if (d.pages().length + d.sheets().length) {
          <section class="block"><h2>Pages and sheets</h2><v-list name="Pages and sheets" whole [rows]="shows()" [cols]="pages()" (opened)="u().show($event)" (menu)="shell.menu($event.event, u().menuOf($event.row))" /></section>
        }
        @if (d.summaries().length) {
          <section class="block"><h2>Summaries <span class="mut">one formula for many rows, used by its name everywhere</span></h2><v-list name="Summaries" whole [rows]="d.summaries()" [cols]="sums()" (opened)="u().show($event)" (menu)="shell.menu($event.event, u().menuOf($event.row))" /></section>
        }
        @if (d.links().length) {
          <section class="block">
            <h2>Links</h2>
            @for (l of d.links(); track l.number) {
              <button type="button" class="line" (click)="u().links(l.number)"><v-icon name="link" /><span><b class="teal">{{ l.text.from[0] }}</b>.{{ l.text.from[1] }} <span class="mut">belongs to</span>&ngsp;<b class="teal">{{ l.text.to[0] }}</b>.{{ l.text.to[1] }}</span><span class="mut">{{ l.text.about }}</span></button>
            }
          </section>
        }
        @if (d.problems().length) {
          <section class="note"><b>{{ plural(d.problems().length, 'thing') }} cannot be shown as they are</b><span>@for (p of d.problems(); track $index) {{{ p.name }}: {{ p.why }}
}</span></section>
        }
      </div>
      <div class="foot"><span class="said">Paste rows anywhere on this page to make a new table.</span></div>
    }
  `,
})
export class Home {
  readonly u = input.required<DatasetUse>();
  protected readonly shell = inject(Shell);
  protected readonly plural = plural;
  protected readonly title = computed(() => this.u().d()!.self()?.text.title ?? this.u().d()!.name.replace(/\.vcol$/, ''));
  protected readonly about = computed(() => {
    const d = this.u().d()!;
    return `${plural(d.tables().length, 'table')}, ${plural(d.pages().length, 'page')}, ${plural(d.sheets().length, 'sheet')}. ${d.self()?.text.about ?? ''}`;
  });
  protected readonly shows = computed<readonly Obj[]>(() => [...this.u().d()!.pages(), ...this.u().d()!.sheets()]);
  /** Which pages and sheets speak of a table. */
  private used(table: string): string {
    const d = this.u().d()!;
    const names = [...d.pages(), ...d.sheets()].filter((o) => this.from(o).includes(table)).map((o) => d.title(o));
    return names.length > 4 ? `${names.slice(0, 3).join(', ')} and ${names.length - 3} more` : names.join(', ');
  }
  private from(o: Obj): readonly string[] {
    const d = this.u().d()!;
    const out = new Set<string>();
    const steps = (table: string | undefined, all: readonly { readonly do: string; readonly table?: unknown }[] = []): void => {
      if (table) out.add(table);
      for (const s of all) if (s.do === 'lookup') out.add(String(s.table));
    };
    if (o.kind === 'sheet') steps((o as Obj<'sheet'>).text.table, (o as Obj<'sheet'>).text.steps);
    if (o.kind === 'page') for (const b of (o as Obj<'page'>).text.rows.flat()) {
      steps(b.table, b.steps);
      const s = d.object('summary', b.summary ?? 0);
      if (s) out.add(s.text.table);
      const t = d.object('sheet', b.sheet ?? 0);
      if (t) steps(t.text.table, t.text.steps);
    }
    return [...out];
  }
  private what(o: Obj): string {
    if (o.kind === 'sheet') return plural((o as Obj<'sheet'>).text.steps?.length ?? 0, 'step');
    const n = new Map<string, number>();
    for (const b of (o as Obj<'page'>).text.rows.flat()) n.set(b.kind, (n.get(b.kind) ?? 0) + 1);
    const word: Readonly<Record<string, string>> = { cross: 'pivot table', whatif: 'what if' };
    return [...n].map(([k, v]) => plural(v, word[k] ?? k)).join(', ') || 'empty';
  }
  protected readonly tables = computed<readonly Col<Table>[]>(() => [
    { title: 'Name', text: (t) => t.name, look: 'teal', width: 176 },
    { title: 'Rows', text: (t) => count(t.rows), look: 'num', right: true, width: 90 },
    { title: 'Columns', text: (t) => t.columns.map((c) => c.name).join(', '), look: 'mut', grow: 3 },
    { title: 'One row is', text: (t) => this.u().d()!.tableObj(t.name)?.text.about ?? '', grow: 2 },
    { title: 'Used in', text: (t) => this.used(t.name), grow: 3 },
  ]);
  protected readonly pages = computed<readonly Col<Obj>[]>(() => {
    const d = this.u().d()!;
    return [
      { title: 'Name', text: (o) => d.title(o), width: 176 },
      { title: 'Kind', text: (o) => o.kind, look: 'mut', width: 90 },
      { title: 'Shows', text: (o) => this.what(o), look: 'mut', grow: 3 },
      { title: 'From', text: (o) => this.from(o).join(', '), look: 'teal', grow: 2 },
      { title: 'Opened first', text: (o) => (d.self()?.text.first === o.number ? 'yes' : ''), grow: 3 },
    ];
  });
  protected readonly sums = computed<readonly Col<Obj<'summary'>>[]>(() => {
    const d = this.u().d()!;
    return [
      { title: 'Title', text: (o) => d.title(o), width: 176 },
      { title: 'Name', text: (o) => o.name, look: 'mono', width: 120 },
      { title: 'Formula', text: (o) => o.text.formula.replace(/^=/, ''), look: 'mono', grow: 3 },
      { title: 'Over all rows of', text: (o) => o.text.table, look: 'teal', grow: 2 },
      { title: 'Value now', text: (o) => shown(this.u().now().get(o.number), 'number', this.u().lookOf(o.number)), look: 'num', right: true, grow: 2 },
    ];
  });
  protected pasted(e: ClipboardEvent): void {
    const t = e.clipboardData?.getData('text/plain');
    if (t?.trim()) this.u().paste(t);
  }
  protected async fromClipboard(): Promise<void> {
    this.u().paste(await navigator.clipboard.readText().catch(() => ''));
  }
  protected async dropped(e: DragEvent): Promise<void> {
    e.preventDefault();
    const f = e.dataTransfer?.files[0];
    if (!f) return;
    // a page is never told where a dropped file lies, so only its text can be taken
    if (/\.(csv|tsv|txt)$/i.test(f.name) && f.size < 16 << 20) this.u().paste(await f.text());
    else this.shell.say(`Choose ${f.name} with "Import": the browser does not say where a dropped file lies`, 'Import', () => this.u().import());
  }
}
