import { size } from '../../../packages/common/data';
import type { Cell, ValueType } from '../../database/src/app/wire/messages';

/** A value in one short line. */
export function cellText(v: Cell | undefined, _type?: ValueType): string {
  if (v === null || v === undefined) return '';
  if (v instanceof Uint8Array) return size(v.length);
  const t = String(v);
  return (t.length > 200 ? `${t.slice(0, 200)}…` : t).replace(/\s+/g, ' ');
}
