import { Component, computed, inject, signal } from '@angular/core';
import { gridColumns } from '../data/schema';
import { Code } from '../state/code';
import { CodeTab } from '../state/code-tab';
import { JsonValue, jsonText } from '../state/runner';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';

const isRow = (v: JsonValue): v is Readonly<Record<string, JsonValue>> => v !== null && typeof v === 'object' && !Array.isArray(v);

/** At the right of a program: its values while it stands still, the fields of its table, and where it stops. */
@Component({
  selector: 'v-details',
  imports: [Icon],
  host: { class: 'details', role: 'complementary', 'aria-label': 'Details' },
  template: `
    <div class="value-head"><h2>Details</h2><button type="button" class="plain small" title="Close" aria-label="Close the details" (click)="work.detailsOpen.set(false)"><v-icon name="close" /></button></div>
    <div class="details-body">
      @if (call(); as c) {
        <h3>Variables</h3>
        @for (v of variables(); track v.name) {
          <div class="detail"><span class="code sql-variable">{{ v.name }}</span><span class="mid">{{ v.type }}</span><span class="detail-end code" [class]="v.look">{{ v.text }}</span></div>
        } @empty {
          <p class="mid">There are none here.</p>
        }
        @if (row(); as r) {
          <h3 class="detail-row"><span>Row</span><span class="sql-variable">OLD</span><span class="sql-variable">NEW</span></h3>
          @for (f of r; track f.name) {
            <div class="detail detail-row" [class.differs]="f.differs"><span class="code">{{ f.name }}</span><span class="code" [class]="f.oldLook">{{ f.old }}</span><span class="code" [class]="f.newLook">{{ f.now }}</span></div>
          }
        }
      }
      @if (fields().length) {
        <h3>Fields of {{ table() }}</h3>
        @for (f of fields(); track f.name) {
          <button type="button" class="detail" [attr.aria-expanded]="field() === f.name" [class.chosen]="field() === f.name" (click)="field.set(field() === f.name ? '' : f.name)">
            <span class="code">{{ f.name }}</span><span class="detail-end mid">{{ f.type }}{{ f.key ? ', key' : '' }}</span>
            @if (field() === f.name) {
              <small>{{ f.words }}</small>
            }
          </button>
        }
      }
      @if (calls().length) {
        <h3>Call stack</h3>
        @for (c of calls(); track $index) {
          <div class="detail" [class.chosen]="!$index"><span class="sql-program">{{ c.name }}</span><span class="detail-end">line {{ c.line }}{{ $index ? '' : ', you are here' }}</span></div>
        }
        <div class="detail"><span class="code">{{ caller() }}</span></div>
      }
      <h3>Breakpoints</h3>
      @for (b of stops(); track $index) {
        <div class="detail"><button type="button" class="sql-program" (click)="work.show(b.tab); b.tab.jump.set(b.line)">{{ b.tab.name() }}</button><span class="detail-end">line {{ b.line }}</span><button type="button" class="plain small" title="Take away" [attr.aria-label]="'Take away the breakpoint in line ' + b.line" (click)="b.tab.toggle(b.line)"><v-icon name="close" /></button></div>
      } @empty {
        <p class="mid">Click beside a line number to stop there.</p>
      }
    </div>
  `,
})
export class DetailsPane {
  protected readonly work = inject(Workspace);
  protected readonly code = inject(Code);
  protected readonly field = signal('');

  protected readonly calls = computed(() => this.code.runner.paused()?.calls ?? []);
  protected readonly call = computed(() => this.calls()[0] ?? null);

  private readonly types = computed(() => {
    const out = new Map<string, string>();
    const text = this.work.code()?.text() ?? '';
    for (const m of text.matchAll(/\bDECLARE\s+([\p{L}\p{N}_]+)\s+([A-Za-z]+(?:\(\d+(?:,\s*\d+)?\))?)/giu)) out.set(m[1]!.toLowerCase(), m[2]!.toUpperCase());
    for (const p of this.work.code()?.head()?.parameters ?? []) out.set(p.name.toLowerCase(), p.type);
    return out;
  });

  protected readonly variables = computed(() =>
    Object.entries(this.call()?.values ?? {})
      .filter(([name, v]) => !(isRow(v) && /^(new|old)$/.test(name)))
      .map(([name, v]) => ({ name, type: this.types().get(name.toLowerCase()) ?? '', text: jsonText(v), look: look(v) })),
  );

  protected readonly row = computed(() => {
    const v = this.call()?.values;
    const now = v?.['new'];
    const old = v?.['old'];
    const names = [...new Set([...(old && isRow(old) ? Object.keys(old) : []), ...(now && isRow(now) ? Object.keys(now) : [])])];
    if (!names.length) return null;
    const at = (r: JsonValue | undefined, name: string): JsonValue | undefined => (r && isRow(r) ? r[name] : undefined);
    return names.map((name) => {
      const a = at(old, name);
      const b = at(now, name);
      return { name, old: a === undefined ? '' : jsonText(a), now: b === undefined ? '' : jsonText(b), oldLook: look(a ?? null), newLook: look(b ?? null), differs: a !== undefined && b !== undefined && JSON.stringify(a) !== JSON.stringify(b) };
    });
  });

  protected readonly table = computed(() => this.work.code()?.head()?.table ?? '');
  protected readonly fields = computed(() => {
    const t = this.work.code();
    const info = t && this.table() ? t.file.table(t.database(), this.table()) : null;
    if (!t || !info) return [];
    return gridColumns(info).map((c) => {
      const word = new RegExp(`(?<![\\p{L}\\p{N}_])${c.name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}(?![\\p{L}\\p{N}_])`, 'iu');
      const used = t.lines().flatMap((l, k) => (word.test(l) ? [k + 1] : []));
      const words = `${c.input?.need ? 'never empty' : 'may be empty'}, ${used.length ? `used in ${used.length === 1 ? 'line' : 'lines'} ${used.join(', ')}` : 'not used here'}`;
      return { name: c.name, type: c.type, key: c.key, words };
    });
  });

  protected readonly caller = computed(() => {
    const s = this.code.runner.now();
    const c = s?.commands[this.code.pausedAt(s)];
    return c ? (this.code.runner.start()?.text.split('\n')[c.line - 1] ?? '').slice(c.column - 1).slice(0, 80) : '';
  });

  protected readonly stops = computed(() => this.work.tabs().flatMap((t) => (t instanceof CodeTab ? [...t.breaks()].sort((a, b) => a - b).map((line) => ({ tab: t, line })) : [])));
}

const look = (v: JsonValue): string => (v === null ? 'mid' : typeof v === 'number' ? 'sql-number' : typeof v === 'string' ? 'sql-text' : '');
