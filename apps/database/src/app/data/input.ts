/** What a person types into a cell becomes a value of its column, or a message. Nothing is rounded or cut in silence. */
import { Param, T } from '../wire/messages';
import type { GridColumn } from './schema';
import { WrongValue } from './sql';

export const NOTHING: Param = { type: T.NONE, value: null };

const UUID = /^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$/i;
const TIME = /^([01]\d|2[0-3]):[0-5]\d(:[0-5]\d(\.\d{1,6})?)?$/;
const DAY = /^(\d{4})-(\d\d)-(\d\d)$/;
const MOMENT = /^(\d{4}-\d\d-\d\d)(?:[ T](\d\d:\d\d(?::\d\d(?:\.\d{1,9})?)?))?$/;

function isDay(s: string): boolean {
  const m = DAY.exec(s);
  if (!m) return false;
  const d = new Date(Date.UTC(Number(m[1]), Number(m[2]) - 1, Number(m[3])));
  d.setUTCFullYear(Number(m[1])); // years below 100 would become 19..
  return d.getUTCMonth() === Number(m[2]) - 1 && d.getUTCDate() === Number(m[3]);
}

export function parseCell(typed: string, c: GridColumn): Param {
  const s = typed.trim();
  const as = c.input?.as;
  const plainText = c.kind === 'text' && as !== 'uuid' && as !== 'time';
  // an empty text is a value of its own; everywhere else an empty field means that there is none
  if (!s && !plainText) return NOTHING;
  const wrong = (what: string): never => {
    throw new WrongValue(`${c.name}: ${what}`);
  };
  switch (c.kind) {
    case 'whole':
      if (!/^[+-]?\d+$/.test(s)) return wrong(`"${s}" is not a whole number`);
      return { type: T.INT, value: BigInt(s) >= -(2n ** 63n) && BigInt(s) < 2n ** 63n ? BigInt(s) : wrong('this number is too large') };
    case 'number': {
      if (!/^[+-]?(\d+\.?\d*|\.\d+)(e[+-]?\d+)?$/i.test(s)) return wrong(`"${s}" is not a number`);
      if (/e/i.test(s)) {
        if (c.type !== 'FLOAT') return wrong('write the number without an exponent');
        return Number.isFinite(Number(s)) ? { type: T.FLOAT, value: Number(s) } : wrong('this number is too large');
      }
      const places = c.input?.places;
      const behind = (s.split('.')[1] ?? '').replace(/0+$/, '').length;
      if (places !== undefined && behind > places) return wrong(`only ${places} digits behind the point`);
      return { type: T.DECIMAL, value: s.replace(/^\+/, '') };
    }
    case 'bool':
      if (/^(true|yes|1)$/i.test(s)) return { type: T.BOOL, value: true };
      if (/^(false|no|0)$/i.test(s)) return { type: T.BOOL, value: false };
      return wrong('true or false');
    case 'date': {
      if (c.input?.day) return isDay(s) ? { type: T.DATE, value: s } : wrong('a date looks like 2026-12-31');
      const m = MOMENT.exec(s);
      if (!m || !isDay(m[1]!) || (m[2] && !TIME.test(m[2].replace(/\.\d+$/, '')))) return wrong('it looks like 2026-12-31 18:30:00');
      return { type: T.DATE, value: s.replace('T', ' ') };
    }
    case 'json':
      try {
        JSON.parse(s);
      } catch {
        return wrong('this is not JSON; a text needs "quotes"');
      }
      return { type: T.JSON, value: s };
    default:
      if (as === 'uuid') return UUID.test(s) ? { type: T.TEXT, value: s.toLowerCase() } : wrong('this is not a UUID');
      if (as === 'time') return TIME.test(s) ? { type: T.TEXT, value: s } : wrong('a time looks like 18:30');
      return { type: T.TEXT, value: typed };
  }
}

/** Do both mean the same? 1.50 and 1.5 do. */
export function alike(a: Param, b: Param): boolean {
  if (a.value === null || b.value === null) return a.value === b.value;
  if (a.type === b.type && a.value === b.value) return true;
  const numeric = (p: Param): boolean => p.type === T.INT || p.type === T.DECIMAL || p.type === T.FLOAT;
  return numeric(a) && numeric(b) ? plain(String(a.value)) === plain(String(b.value)) : String(a.value) === String(b.value);
}

function plain(s: string): string {
  const m = /^([+-]?)0*(\d*)(?:\.(\d*?)0*)?$/.exec(s);
  if (!m) return s;
  const digits = `${m[2] || '0'}${m[3] ? `.${m[3]}` : ''}`;
  return m[1] === '-' && digits !== '0' ? `-${digits}` : digits;
}
