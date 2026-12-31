/** Where a key works. Two actions never share one when both can be meant. */
type Where = 'app' | 'code' | 'table';

interface Shape {
  readonly id: string;
  readonly group: string;
  readonly name: string;
  readonly key: string;
  readonly where: Where;
}

/** Every action with a key of its own, and the key it is delivered with. */
export const ACTIONS = [
  { id: 'overview', group: 'Go to', name: 'Overview', key: 'Alt+1', where: 'app' },
  { id: 'programs', group: 'Go to', name: 'Programs', key: 'Alt+2', where: 'app' },
  { id: 'approval', group: 'Go to', name: 'Approval', key: 'Alt+3', where: 'app' },
  { id: 'users', group: 'Go to', name: 'Users', key: 'Alt+4', where: 'app' },
  { id: 'cluster', group: 'Go to', name: 'Cluster', key: 'Alt+5', where: 'app' },
  { id: 'settings', group: 'Go to', name: 'Settings', key: 'Ctrl+,', where: 'app' },
  { id: 'find', group: 'Go to', name: 'Find a table or program', key: 'Ctrl+K', where: 'app' },
  { id: 'list', group: 'Go to', name: 'List at the left', key: 'Ctrl+B', where: 'app' },
  { id: 'commands', group: 'Window', name: 'Search everything: tables, programs, commands, settings', key: 'Alt+K', where: 'app' },
  { id: 'beside', group: 'Window', name: 'Two tables side by side', key: 'Alt+J', where: 'app' },
  { id: 'layouts', group: 'Window', name: 'Layouts', key: 'Alt+L', where: 'app' },
  { id: 'open', group: 'File', name: 'Open', key: 'Ctrl+O', where: 'app' },
  { id: 'save', group: 'File', name: 'Save', key: 'Ctrl+S', where: 'app' },
  { id: 'export', group: 'File', name: 'Export', key: 'Ctrl+E', where: 'app' },
  { id: 'export-as', group: 'File', name: 'Export as', key: 'Ctrl+Shift+E', where: 'app' },
  { id: 'undo', group: 'Table', name: 'Undo', key: 'Ctrl+Z', where: 'table' },
  { id: 'cell', group: 'Table', name: 'Change the cell', key: 'F2', where: 'table' },
  { id: 'all', group: 'Run', name: 'Run all', key: 'Ctrl+Shift+Enter', where: 'code' },
  { id: 'next', group: 'Run', name: 'Run next, or the query', key: 'Ctrl+Enter', where: 'code' },
  { id: 'marked', group: 'Run', name: 'Run selected', key: 'Alt+Enter', where: 'code' },
  { id: 'stop', group: 'Run', name: 'Stop', key: 'Shift+F8', where: 'code' },
  { id: 'debug', group: 'Debug', name: 'Debug', key: 'F9', where: 'code' },
  { id: 'go', group: 'Debug', name: 'Continue', key: 'F8', where: 'code' },
  { id: 'over', group: 'Debug', name: 'Over', key: 'F10', where: 'code' },
  { id: 'into', group: 'Debug', name: 'Into', key: 'F11', where: 'code' },
  { id: 'out', group: 'Debug', name: 'Out', key: 'Shift+F11', where: 'code' },
  { id: 'here', group: 'Debug', name: 'To here', key: 'Ctrl+F10', where: 'code' },
  { id: 'break', group: 'Debug', name: 'Breakpoint in this line', key: 'Ctrl+F9', where: 'code' },
] as const satisfies readonly Shape[];

export type ActionId = (typeof ACTIONS)[number]['id'];
export type OwnKeys = Readonly<Partial<Record<ActionId, string>>>;

/** `Ctrl+Alt+Shift+K`; null: only Ctrl, Alt or Shift so far, or a letter that somebody writes. Cmd counts as Ctrl. */
export function keyName(e: KeyboardEvent): string | null {
  if (['Control', 'Alt', 'Shift', 'Meta', 'AltGraph', 'Dead', 'Process', 'Unidentified', 'CapsLock'].includes(e.key) || e.isComposing || e.getModifierState('AltGraph')) return null;
  // with Alt some systems write another sign; the key itself is meant
  const plain = e.altKey ? /^(?:Digit|Key)(.)$/.exec(e.code)?.[1] : undefined;
  const key = plain ?? (e.key === ' ' ? 'Space' : e.key.length === 1 ? e.key.toUpperCase() : e.key);
  return `${e.ctrlKey || e.metaKey ? 'Ctrl+' : ''}${e.altKey ? 'Alt+' : ''}${e.shiftKey ? 'Shift+' : ''}${key}`;
}

const BROWSER = new Set(['Ctrl+W', 'Ctrl+T', 'Ctrl+N', 'Ctrl+Shift+W', 'Ctrl+Shift+T', 'Ctrl+Shift+N', 'Ctrl+Shift+P', 'Ctrl+Tab', 'Ctrl+Shift+Tab', 'Ctrl+R', 'Ctrl+Shift+R', 'Ctrl+L', 'Ctrl+Q', 'Ctrl+Shift+I', 'F5', 'Ctrl+F5', 'F12', 'Alt+F4', 'Alt+ArrowLeft', 'Alt+ArrowRight', 'Alt+Home']);
const WRITING = new Set(['Ctrl+C', 'Ctrl+V', 'Ctrl+X', 'Ctrl+A', 'Ctrl+Y', 'Ctrl+Shift+Z', 'Ctrl+Backspace', 'Ctrl+Delete', 'Ctrl+Home', 'Ctrl+End']);

/** Why this can be no key of an action; null: it can. */
export function problemOf(key: string): string | null {
  if (BROWSER.has(key)) return `The browser needs ${key} itself.`;
  if (WRITING.has(key) || /Arrow|Page(Up|Down)$/.test(key)) return `${key} is needed for writing and moving.`;
  if (/^(Shift\+)?F\d{1,2}$/.test(key)) return null;
  if (!/^(Ctrl\+|Alt\+)+(Shift\+)?.+$/.test(key)) return 'Take a key together with Ctrl or Alt, or one of F1 to F12.';
  return /(Escape|Tab)$/.test(key) ? 'Escape and Tab keep their meaning.' : null;
}

export const keyOf = (own: OwnKeys, id: ActionId): string => own[id] ?? ACTIONS.find((a) => a.id === id)!.key;

/** Which other action has this key where both could be meant. */
export function holderOf(own: OwnKeys, id: ActionId, key: string): (typeof ACTIONS)[number] | undefined {
  const mine = ACTIONS.find((a) => a.id === id)!.where;
  return ACTIONS.find((a) => a.id !== id && keyOf(own, a.id) === key && (a.where === mine || a.where === 'app' || mine === 'app'));
}

/** The action of a key press in one of these places. */
export function actionOf(own: OwnKeys, e: KeyboardEvent, where: Where): ActionId | null {
  const key = keyName(e);
  const mine = key ? ACTIONS.filter((a) => a.where === where && keyOf(own, a.id) === key) : [];
  // a key that a person has chosen comes before one that was delivered later
  return (mine.find((a) => own[a.id]) ?? mine[0])?.id ?? null;
}
