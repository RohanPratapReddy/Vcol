/** Steps in words, and what each kind asks for. The engine runs them; here they are only described. */
import { plural } from '../../packages/common/data';
import type { IconName } from '../../packages/common/ui/icons';
import { By, Cond, Dataset, Measure, Step, columnOfBy, dimWord, listOf, measureWord, say } from './model';
import { Val } from './values';

export type FieldKind = 'column' | 'columns' | 'text' | 'number' | 'tick' | 'pick' | 'values' | 'names' | 'table' | 'take';
export interface FieldOf {
  readonly name: string;
  readonly word: string;
  readonly kind: FieldKind;
  readonly of?: readonly (readonly [Val, string])[];
  readonly note?: string;
  readonly must?: boolean;
}
export interface StepKind {
  readonly do: string;
  readonly word: string;
  readonly note: string;
  readonly group: string;
  readonly icon: IconName;
  readonly first: (d: Dataset, columns: readonly string[], numbers: readonly string[]) => Step;
  /** Without it the step has a form of its own. */
  readonly fields?: readonly FieldOf[];
}
const one = (c: readonly string[]): string => c[0] ?? '';
export const STEPS: readonly StepKind[] = [
  { do: 'filter', word: 'Filter', note: 'only rows that fit', group: 'Choose rows', icon: 'filter', first: () => ({ do: 'filter', where: { all: [] } }) },
  { do: 'unique', word: 'No doubles', note: 'each only once', group: 'Choose rows', icon: 'copy', first: () => ({ do: 'unique' }), fields: [{ name: 'columns', word: 'Same in', kind: 'columns', note: 'Of rows that are the same in these columns the first one stays. None chosen: all columns.' }] },
  { do: 'limit', word: 'First rows', note: 'the first 100', group: 'Choose rows', icon: 'text', first: () => ({ do: 'limit', count: 100 }), fields: [{ name: 'count', word: 'How many', kind: 'number', must: true }, { name: 'start', word: 'Leave out before', kind: 'number' }] },
  { do: 'sort', word: 'Sort', note: 'by one or more columns', group: 'Order', icon: 'sort', first: (_, c) => ({ do: 'sort', by: [{ column: one(c) }] }) },
  { do: 'group', word: 'Group', note: 'one line for each value', group: 'Sum up', icon: 'group', first: (_, c) => ({ do: 'group', by: [one(c)], values: [{ do: 'count', name: 'Rows' }] }) },
  { do: 'pivot', word: 'Pivot table', note: 'values become columns', group: 'Sum up', icon: 'grid', first: (_, c) => ({ do: 'pivot', rows: [one(c)], columns: c[1] ? [c[1]] : [], values: [{ do: 'count', name: 'Rows' }] }), fields: [{ name: 'rows', word: 'Rows', kind: 'columns', must: true }, { name: 'columns', word: 'Columns', kind: 'columns', must: true }, { name: 'values', word: 'Values', kind: 'values', must: true }, { name: 'totals', word: 'With totals', kind: 'tick' }] },
  { do: 'unpivot', word: 'Columns to rows', note: 'the way back', group: 'Sum up', icon: 'tiles', first: () => ({ do: 'unpivot', columns: [], name: 'name', value: 'value' }), fields: [{ name: 'columns', word: 'Columns', kind: 'columns', must: true }, { name: 'name', word: 'Name of the first new column', kind: 'text', must: true }, { name: 'value', word: 'Name of the second', kind: 'text', must: true }, { name: 'keep_blanks', word: 'Keep empty cells', kind: 'tick' }] },
  { do: 'spill', word: 'Open a list', note: 'one row for each entry', group: 'Sum up', icon: 'unfold', first: (_, c) => ({ do: 'spill', formula: `=[${one(c)}]` }), fields: [{ name: 'formula', word: 'List', kind: 'text', must: true, note: 'A column with lists, such as =[tags], or a formula that gives several values.' }] },
  { do: 'totals', word: 'Totals', note: 'a line below', group: 'Sum up', icon: 'sum', first: () => ({ do: 'totals', values: [{ do: 'count', name: 'Rows' }] }), fields: [{ name: 'values', word: 'Line below', kind: 'values', must: true }] },
  { do: 'formula', word: 'Formula', note: 'a new column', group: 'Change columns', icon: 'addcol', first: () => ({ do: 'formula', name: '', formula: '=' }) },
  { do: 'select', word: 'Choose columns', note: 'which, in which order', group: 'Change columns', icon: 'choose-fields', first: (_, c) => ({ do: 'select', columns: c }), fields: [{ name: 'columns', word: 'Columns', kind: 'columns', must: true, note: 'They stand in the order in which they are ticked.' }] },
  { do: 'hide', word: 'Hide', note: 'keep, but do not show', group: 'Change columns', icon: 'not-shown', first: () => ({ do: 'hide', columns: [] }), fields: [{ name: 'columns', word: 'Columns', kind: 'columns', must: true }] },
  { do: 'rename', word: 'Rename', note: 'only in this sheet', group: 'Change columns', icon: 'input', first: () => ({ do: 'rename', names: {} }), fields: [{ name: 'names', word: 'New name', kind: 'names', must: true }] },
  { do: 'split', word: 'Split', note: 'one text into several', group: 'Change columns', icon: 'comp', first: (_, c) => ({ do: 'split', column: one(c), by: ' ', into: ['first', 'second'] }), fields: [{ name: 'column', word: 'Column', kind: 'column', must: true }, { name: 'by', word: 'At', kind: 'text', must: true }, { name: 'into', word: 'New columns', kind: 'text', must: true, note: 'Names with commas between them.' }, { name: 'keep', word: 'Keep the column, too', kind: 'tick' }] },
  { do: 'clean', word: 'Clean', note: 'blanks, capitals', group: 'Change columns', icon: 'care', first: () => ({ do: 'clean', columns: [], how: 'trim' }), fields: [{ name: 'columns', word: 'Columns', kind: 'columns', must: true }, { name: 'how', word: 'Do', kind: 'pick', of: [['trim', 'cut blanks at the ends'], ['clean', 'take out signs that nobody sees'], ['lower', 'all small letters'], ['upper', 'all capitals'], ['proper', 'Each Word With A Capital']] }] },
  { do: 'convert', word: 'Convert', note: 'text to number, date', group: 'Change columns', icon: 'input', first: (_, c) => ({ do: 'convert', columns: [one(c)], to: 'number' }), fields: [{ name: 'columns', word: 'Columns', kind: 'columns', must: true }, { name: 'to', word: 'To', kind: 'pick', of: [['number', 'number'], ['text', 'text'], ['date', 'date'], ['datetime', 'date and time'], ['logical', 'yes or no']] }] },
  { do: 'replace', word: 'Replace', note: 'one value by another', group: 'Change columns', icon: 'refresh', first: () => ({ do: 'replace', columns: [], old: '', new: '', whole: true }), fields: [{ name: 'columns', word: 'Columns', kind: 'columns', must: true }, { name: 'old', word: 'Find', kind: 'text' }, { name: 'new', word: 'Put', kind: 'text', note: 'Nothing: an empty cell.' }, { name: 'whole', word: 'Only whole cells', kind: 'tick' }, { name: 'match_case', word: 'A is not a', kind: 'tick' }] },
  { do: 'fill', word: 'Fill', note: 'empty cells from above', group: 'Change columns', icon: 'folderin', first: () => ({ do: 'fill', columns: [], direction: 'down' }), fields: [{ name: 'columns', word: 'Columns', kind: 'columns', must: true }, { name: 'direction', word: 'Take from', kind: 'pick', of: [['down', 'the row above'], ['up', 'the row below']] }] },
  { do: 'lookup', word: 'Look up', note: 'from another table', group: 'Change columns', icon: 'link', first: (d) => ({ do: 'lookup', table: d.tables()[1]?.name ?? '', on: [], take: [] }), fields: [{ name: 'table', word: 'From', kind: 'table', must: true }, { name: 'take', word: 'Take', kind: 'take', must: true }, { name: 'kind', word: 'Rows without a partner', kind: 'pick', of: [['left', 'stay, with empty cells'], ['inner', 'are left out']] }] },
  { do: 'window', word: 'Row before and after', note: 'rank, running sum', group: 'Change columns', icon: 'chart', first: (_, c, n) => (n.length ? { do: 'window', function: 'running_sum', column: one(n), name: 'running sum' } : { do: 'window', function: 'row_number', column: one(c), name: 'number' }), fields: [{ name: 'function', word: 'Do', kind: 'pick', of: [['running_sum', 'running sum'], ['rank', 'rank'], ['row_number', 'number of the row'], ['previous', 'the row before'], ['next', 'the row after'], ['difference', 'difference to the row before'], ['change', 'change against the row before'], ['moving_average', 'mean of the last rows'], ['percent_of_total', 'share of all']] }, { name: 'column', word: 'Of', kind: 'column', must: true }, { name: 'order', word: 'In the order of', kind: 'column' }, { name: 'by', word: 'Start anew for each', kind: 'columns' }, { name: 'count', word: 'How many rows', kind: 'number' }, { name: 'name', word: 'Name', kind: 'text', must: true }] },
  { do: 'mark', word: 'Colours', note: 'by a rule', group: 'Show', icon: 'colours', first: () => ({ do: 'mark' }) },
];

export const stepKind = (s: Step): StepKind | undefined => STEPS.find((k) => k.do === s.do);
const names = (v: unknown, most = 3): string => {
  const l = listOf(v as string | readonly string[]).map(String);
  return l.length > most ? `${l.slice(0, most - 1).join(', ')} and ${l.length - most + 1} more` : l.join(', ');
};
/** One line about a step. */
export function stepWord(d: Dataset, s: Step): string {
  const by = listOf(s['by'] as By | readonly By[]);
  const v = listOf(s['values'] as Measure | readonly Measure[]);
  switch (s.do) {
    case 'filter': {
      const w = Array.isArray(s['where']) ? { all: s['where'] as Cond[] } : (s['where'] as Cond);
      const t = say(w);
      return t ? t[0]!.toUpperCase() + t.slice(1) : 'All rows';
    }
    case 'formula':
      return `${String(s['name'])} = ${String(s['formula']).replace(/^=/, '').replace(/[[\]]/g, '').replaceAll('*', '×')}`;
    case 'sort': {
      const l = by.map((b) => (typeof b === 'string' ? { column: b.replace(/^-/, ''), desc: b.startsWith('-') } : { column: b.column, desc: !!(b as { desc?: boolean }).desc }));
      return l.length === 1 ? `By ${l[0]!.column}, ${l[0]!.desc ? 'largest first' : 'smallest first'}` : `By ${l.map((b) => b.column).join(', then ')}`;
    }
    case 'group':
      return `One line for each ${by.map(dimWord).join(' and ')}${v.length ? `: ${v.map((m) => measureWord(d, m)).join(', ')}` : ''}`;
    case 'pivot':
      return `${names(listOf(s['rows'] as By).map(columnOfBy))} by ${names(listOf(s['columns'] as By).map(columnOfBy))}`;
    case 'unpivot':
      return `${names(s['columns'])} below each other`;
    case 'lookup':
      return `${names(s['take'])} from ${String(s['table'])}`;
    case 'select':
      return `Only ${names(s['columns'])}`;
    case 'hide':
      return `Without ${names(s['columns'])}`;
    case 'rename':
      return Object.entries((s['names'] ?? {}) as Record<string, string>).map(([a, b]) => `${a} is called ${b}`).join(', ') || 'New names';
    case 'limit':
      return `The first ${plural(Number(s['count']), 'row')}${s['start'] ? ` after ${String(s['start'])}` : ''}`;
    case 'unique':
      return listOf(s['columns'] as string[]).length ? `Each ${names(s['columns'])} once` : 'Each row once';
    case 'split':
      return `${String(s['column'])} in parts`;
    case 'clean':
      return `${names(s['columns'])} cleaned`;
    case 'convert':
      return `${names(s['columns'])} as ${String(s['to'])}`;
    case 'replace':
      return `"${String(s['old'])}" becomes ${s['new'] ? `"${String(s['new'])}"` : 'empty'}`;
    case 'fill':
      return `Empty ${names(s['columns'])} filled`;
    case 'window':
      return `${String(s['name'])}: ${String(s['function']).replaceAll('_', ' ')} of ${String(s['column'])}`;
    case 'totals':
      return `Below: ${v.map((m) => measureWord(d, m)).join(', ')}`;
    case 'spill':
      return `${String(s['formula']).replace(/^=/, '').replace(/[[\]]/g, '')}, one row for each`;
    default:
      return s.do;
  }
}
/** Which columns a step makes itself: what a broken step may be missing. */
export function makes(s: Step): readonly string[] {
  if (s.do === 'formula' || s.do === 'window') return [String(s['name'])];
  if (s.do === 'lookup') return listOf(s['take'] as string[]);
  if (s.do === 'split') return listOf(s['into'] as string[]);
  if (s.do === 'rename') return Object.values((s['names'] ?? {}) as Record<string, string>);
  if (s.do === 'unpivot') return [String(s['name']), String(s['value'])];
  if (s.do === 'group') return listOf(s['values'] as Measure[]).map((m) => m.name ?? '').filter(Boolean);
  return [];
}
/** Is anything still to be said before the step can run? */
export function unready(s: Step): string {
  const k = stepKind(s);
  if (s.do === 'formula') return !String(s['name']).trim() ? 'a name' : String(s['formula']).replace(/^=/, '').trim() ? '' : 'a formula';
  for (const f of k?.fields ?? []) {
    const v = s[f.name];
    if (!f.must) continue;
    if (v === undefined || v === '' || (Array.isArray(v) && !v.length) || (f.kind === 'names' && !Object.keys(v as object).length)) return f.word.toLowerCase();
  }
  if (s.do === 'lookup' && !listOf(s['on'] as unknown[]).length) return 'a link between the tables';
  return '';
}
