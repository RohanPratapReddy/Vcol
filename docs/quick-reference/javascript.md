# JavaScript

The most used calls.

> **Status:** draft for version 0.0.0. More: [JavaScript and TypeScript](../sdk/javascript.md). The calls are those of its tested examples.

## Write

```js
const vcol = require('vcol');
await vcol.write('t.vcol', { id: { kind: 'i32', values: [1, 2] }, name: ['a', null] });
await vcol.append('t.vcol', { id: { kind: 'i32', values: [3] }, name: ['c'] });
await vcol.deleteRows('t.vcol', [0], { keepDays: 30 });
```

## Read

```js
const t = await vcol.Table.open('t.vcol');
t.rows;  t.names;
const { name } = await t.read({ columns: ['name'] });
await t.filter([['id', '>', 1]]);
for await (const b of await t.scan({ columns: ['id'], batchRows: 65536 })) b.columns.id.toArray();
t.close();
```

## Database

```js
const db = await vcol.Database.open('shop.vcol', { create: true });
const { rows } = await db.exec('SELECT * FROM t WHERE id = ?', [1]);
await db.transaction(async (d) => { await d.exec('DELETE FROM t'); });
await db.doc({ find: 'notes' });
await db.close();
```

## Errors

`VcolError`: `kind`, `code`, `busy` (try again), `conflict` (begin again). Files from strangers: `Table.openSafe`.

---

[Back to the overview](README.md)
