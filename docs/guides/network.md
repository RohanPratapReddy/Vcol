# Files over the network

Serve a folder and use it from elsewhere.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux, both sides on one computer. The protocol was not examined by anybody outside the project.

`vcol net` works with files on another computer. Everything between them is encrypted.

## Keys

Each side makes a pair of keys once:

```bash
vcol keygen server --pq       # on the server
vcol keygen me --pq           # on your computer; prints your fingerprint
```

Take `server.pub` to your computer, by a way that you trust. The `.key` files never leave their computers.

## Serving

The server has a list of who may come, one line for each: fingerprint, letters, and a folder if they may only go there.

```text
8b9bf7d3ade63f3a9d346f2ee109f4567a49f15acabb911a035ae21bf87c61b2 rw
```

```bash
vcol net serve data --key server.key --clients clients.txt --listen :8266
```

Without `--listen` only this computer can connect. Put the port behind a VPN or a firewall when it matters.

## Connecting

```bash
vcol net ls  host --key me.key --server server.pub
vcol net get host sales.vcol --key me.key --server server.pub
vcol net put host sales.vcol --key me.key --server server.pub
vcol net cat host sales.vcol --key me.key --server server.pub
vcol net sql host shop.vcol "SELECT count(*) FROM orders" --key me.key --server server.pub
```

A file that is there in an older state is sent as its differences. `sql` and `work` run on the server and send only the answer. `cat` reads a file without copying it: only the parts that are needed come over the network.

When a connection breaks during a change, the message says whether the change was made or whether nobody knows. In the second case look before you repeat it.

## Following changes

`vcol net follow host shop.vcol copy.vcol two` keeps a live copy of a database here. See [Replication](replication.md).

## Rights

`r` read, `w` change, `u` send files, `f` follow, `p` programs. Give `u` only to people whose files you would open: they are read on the server as your own are. In place of the list the server can use the [users](security.md#users) of the installation.

---

[Back to the overview](README.md)
