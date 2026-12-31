/** Which rows a mark, a cell or a choice stands for, as steps that a person can read and keep. */
import { Block, By, ChoiceOf, Cond, Dataset, Dim, SheetOf, Step, columnOfBy, unitOf } from './model';
import { Val } from './values';

const day = (d: Date): string => d.toISOString().slice(0, 10);
/** First and last day of the part of time that begins at `v`. */
export function spanOf(v: string, unit: string): readonly [string, string] {
  const d = new Date(`${v.slice(0, 10)}T00:00Z`);
  const [y, m, n] = [d.getUTCFullYear(), d.getUTCMonth(), d.getUTCDate()];
  const last = { year: Date.UTC(y + 1, 0, 0), quarter: Date.UTC(y, m - (m % 3) + 3, 0), month: Date.UTC(y, m + 1, 0), week: Date.UTC(y, m, n + 6) }[unit] ?? d.getTime();
  return [v.slice(0, 10), day(new Date(last))];
}
const PARTS: Readonly<Record<string, string>> = { month_of_year: 'MONTH([$])', day_of_month: 'DAY([$])', day_of_week: 'WEEKDAY([$], 2)', hour_of_day: 'HOUR([$])' };
export interface At {
  readonly by: By | Dim;
  readonly value: Val;
}
/** Only the rows at these places. */
export function stepsAt(places: readonly At[]): readonly Step[] {
  const out: Step[] = [];
  const all: Cond[] = [];
  const own: string[] = [];
  for (const { by, value } of places) {
    const [column, unit, step] = [columnOfBy(by as By), unitOf(by as By), typeof by === 'object' ? (by as { step?: number }).step : undefined];
    if (value === null) all.push({ column, is: 'blank' });
    else if (unit && PARTS[unit]) {
      const name = `${unit.replaceAll('_', ' ')} of ${column}`;
      out.push({ do: 'formula', name, formula: `=${PARTS[unit].replace('$', column)}` });
      own.push(name);
      all.push({ column: name, is: 'equals', value });
    } else if (unit === 'hour' || unit === 'minute') all.push({ column, is: 'at_least', value });
    else if (unit) {
      const [from, to] = spanOf(String(value), unit);
      all.push({ column, is: 'between', from, to });
    } else if (step && typeof value === 'number') all.push({ all: [{ column, is: 'at_least', value }, { column, is: 'less', value: value + step }] });
    else all.push({ column, is: 'in', values: [value] });
  }
  if (all.length) out.push({ do: 'filter', where: { all } });
  if (own.length) out.push({ do: 'hide', columns: own });
  return out;
}
/** What a choice of the page asks of the rows; null: nothing. */
export function choiceCond(c: ChoiceOf, v: Val): Cond | null {
  const column = c.column[1];
  if (v === null || v === undefined) return null;
  if (Array.isArray(v)) return v.length ? { column, is: 'in', values: v } : null;
  if (typeof v === 'object') {
    const p = v as { value?: string; count?: number; from?: Val; to?: Val };
    if (p.value) return { column, is: 'period', value: p.value, ...(p.count ? { count: p.count } : {}) };
    const [a, b] = [p.from ?? null, p.to ?? null];
    if (a === null && b === null) return null;
    return a === null ? { column, is: 'at_most', value: b } : b === null ? { column, is: 'at_least', value: a } : { column, is: 'between', from: a, to: b };
  }
  return c.kind === 'search' ? (v === '' ? null : { column, is: 'contains', value: v }) : { column, is: 'in', values: [v] };
}
export function reaches(d: Dataset, table: string, c: ChoiceOf): boolean {
  return c.column[0] === table || d.reached(table).some((r) => r.table.name === c.column[0]);
}
/** The table of a block, and its steps with the choices of the page. */
export function rowsBehind(d: Dataset, b: Block, choices: readonly ChoiceOf[], chosen: Readonly<Record<string, Val>>, at: readonly At[] = []): { readonly table: string; readonly steps: readonly Step[] } | null {
  const sheet = b.sheet ? (d.object('sheet', b.sheet)?.text as SheetOf | undefined) : undefined;
  const table = b.table ?? sheet?.table ?? (b.summary ? d.object('summary', b.summary)?.text.table : undefined);
  if (!table) return null;
  const own = (sheet?.steps ?? b.steps ?? []).filter((s) => !s.off);
  const conds = choices.filter((c) => !b.without?.includes(c.id) && reaches(d, table, c)).flatMap((c) => {
    const w = choiceCond(c, chosen[c.id] ?? null);
    return w ? [w] : [];
  });
  const made = new Set(own.flatMap((s) => (s.do === 'lookup' ? (s['take'] as string[]) : s.do === 'formula' ? [String(s['name'])] : [])));
  const need = [...conds.map((c) => (c as { column: string }).column), ...at.map((a) => columnOfBy(a.by as By))].filter((c) => !made.has(c));
  // the choice comes before all sums, but after the columns that it asks about
  let far = 0;
  while (own[far]?.do === 'lookup') far++;
  return { table, steps: [...d.fetch(table, need), ...own.slice(0, far), ...(conds.length ? [{ do: 'filter', where: conds.length === 1 ? conds[0] : { all: conds } }] : []), ...own.slice(far), ...stepsAt(at)] };
}

const named = (v: unknown, out: Set<string>): void => {
  if (Array.isArray(v)) v.forEach((x) => named(x, out));
  else if (v && typeof v === 'object') for (const [k, x] of Object.entries(v)) if (k === 'column' && typeof x === 'string') out.add(x);
  else if (k !== 'value' && k !== 'values' && typeof x === 'object') named(x, out);
};
/** A block with the steps that bring its far columns; steps that nothing needs any more go. */
export function withFar(d: Dataset, b: Block): Block {
  if (!b.table) return b;
  const links = d.reached(b.table).map((r) => `${r.table.name}|${r.link.text.from[1]}|${r.link.text.to[1]}`);
  const mine = (b.steps ?? []).filter((s) => !(s.do === 'lookup' && links.includes([s['table'], ...((s['on'] as string[][])[0] ?? [])].join('|')) && Object.keys(s).every((k) => ['do', 'table', 'on', 'take'].includes(k))));
  const need = new Set<string>();
  named([b.chart, b.down, b.across, b.values, mine], need);
  for (const m of [...(b.values ?? []), ...(b.chart ? [b.chart.y].flat() : [])]) if (m && 'values' in m) named((m as { values: unknown }).values, need);
  for (const x of [b.chart?.x, b.chart?.series, b.chart?.size, ...(b.down ?? []), ...(b.across ?? [])]) if (typeof x === 'string') need.add(x);
  const made = new Set(mine.map((s) => String(s['name'] ?? '')));
  const steps = [...d.fetch(b.table, [...need].filter((c) => !made.has(c))), ...mine];
  const { steps: _, ...rest } = b;
  return steps.length ? { ...rest, steps } : rest;
}
/** The steps a person made, without the ones that only bring far columns. */
export function ownSteps(d: Dataset, b: Block): readonly Step[] {
  return withFar(d, { id: 0, width: 0, kind: '', table: b.table ?? '', steps: (b.steps ?? []).filter((s) => s.do !== 'lookup') }).steps?.filter((s) => s.do !== 'lookup') ?? [];
}
