# JavaScript and TypeScript

The Node.js binding.

> **Status:** draft for version 0.0.0. The programs on this page were run on Linux; the installation commands were not.

## Install

Node.js 18.17 or newer, a C compiler, Python (for `node-gyp`), and the [installed library](../getting-started/installation.md#building-from-source). The package is not in the npm registry; install it from the folder of the repository:

```bash
npm install /path/to/Vcol/vcol/src/backend/porting/javascript
```

pnpm runs no build unasked: `pnpm approve-builds` allows it.

## First program

```js
const vcol = require('vcol');

async function main() {
  await vcol.write('sales.vcol', {
    id: { kind: 'i32', values: [1, 2, 3] },
    product: ['tea', 'coffee', null],
    price: [3.5, 5.25, 4],
  });

  const t = await vcol.Table.open('sales.vcol');
  console.log(t.rows, t.names);                    // 3 [ 'id', 'product', 'price' ]
  const { product, price } = await t.read({ columns: ['product', 'price'] });
  console.log(product.toArray(), price.values);    // values: a Float64Array
  console.log(await t.filter([['price', '>', 3.9]]));
  for await (const batch of await t.scan({ columns: ['id'], batchRows: 2 })) console.log(batch.columns.id.toArray());
  t.close();

  await vcol.append('sales.vcol', { id: { kind: 'i32', values: [4] }, product: ['milk'], price: [1.2] });
  await vcol.deleteRows('sales.vcol', [0], { keepDays: 30 });     // for 30 days this can be undone
}

main();
```

An array gets its type from its first value. JavaScript cannot tell 1 from 1.0, so an array of numbers becomes `f64`; for whole numbers use a typed array or `{ kind: 'i32', values }`.

## Promises

Every call that works on a file is there twice: `read()` gives a promise and leaves the thread of JavaScript free, `readSync()` waits. Promises of one table, writer or database take turns by themselves.

Close what you open. `using` and `await using` do it where the runtime has them.

## Errors

Errors are a `VcolError` with `kind` (a word such as `"corrupt"`), `code`, `busy` and `conflict`:

```js
try {
  await vcol.Table.open('missing.vcol');
} catch (e) {
  console.log(e instanceof vcol.VcolError, e.kind, e.busy);
}
```

`busy`: somebody else has the lock, try again. `conflict`: another writer changed the same rows, begin the transaction again. An error answer to a key command is a `KeyError`.

A file from somebody else is opened with `Table.openSafe`, never with `open`; see [safe files](../getting-started/concepts.md#safe-files).

## Databases

```js
const db = await vcol.Database.open('shop.vcol', { create: true });
await db.exec('CREATE TABLE products (id serial PRIMARY KEY, name text, price numeric(10,2))');
await db.exec('INSERT INTO products (name, price) VALUES (?, ?)', ['tea', new vcol.Decimal('3.50')]);
const { rows } = await db.exec('SELECT name, price FROM products WHERE price < ?', [4]);
console.log(rows[0][0], String(rows[0][1]));       // tea 3.50

await db.transaction(async (d) => {
  await d.exec('UPDATE products SET price = price + 1');
});                                                // commits; an error rolls back

await db.doc({ insert: 'notes', documents: [{ _id: 1, text: 'hello' }] });
console.log(await db.doc({ find: 'notes' }));
await db.close();
```

Values belong into the list, never into the text of the command. Decimals and dates are `Decimal` and `SqlDate`, so that no digit is lost; whole numbers that a number cannot hold are a `bigint`. An `AbortSignal` ends a command: `exec(sql, params, { signal })`.

## Types

The package brings its types for TypeScript:

```ts
import { Database, Table, type SqlResult } from 'vcol';

const t: Table = Table.openSync('sales.vcol');
const n: number = t.rows;
t.close();

async function names(db: Database): Promise<string[]> {
  const r: SqlResult<[string]> = await db.exec<[string]>('SELECT name FROM products');
  return r.rows.map((row) => row[0]);
}
```

`FileSystem` has a second form of every call that waits: `read` gives a promise, `readSync` the bytes.

## Supported runtimes

Node.js 18.17 and newer, also in worker threads; a handle belongs to the thread that opened it. The native part uses only Node-API 8, so it need not be built again for a newer Node.js. Browsers cannot use this package. Bun and Deno were not tried.

---

[Back to the overview](README.md)
