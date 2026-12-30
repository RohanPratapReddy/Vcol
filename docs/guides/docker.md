# Docker

Vcol in a container.

> **Status:** draft for version 0.0.0. Image and service were tested by the project on Linux; they were not built again for this page. No image is published.

## The image

```bash
docker build -f vcol/src/backend/porting/docker/Dockerfile -t vcol .
docker run --rm -v "$PWD:/data" --user "$(id -u):$(id -g)" vcol head items.vcol
```

The image holds the program `vcol` and nothing to build with. Its command is any command of `vcol`, or `serve`.

## Compose

`serve` takes [tasks](workers.md) as JSON over HTTP from other containers, on a socket file:

```bash
docker compose -f vcol/src/backend/porting/docker/compose.yaml up --build
```

| | |
|---|---|
| `POST /work` | a task |
| `GET /state` | how much runs |
| `GET /health` | whether it is well |

It can listen on a port too (`VCOL_LISTEN=":8265"`), only with a token and **without TLS**: keep it inside a network of containers.

## Volumes and rights

- Data belongs into `/data`, on a volume. The container runs as user 10001, so this user needs the right to write there, or you name another one with `--user`.
- Use a disk of the computer. Locks do not work reliably on network drives.
- The file in `compose.yaml` makes everything but `/data`, `/run/vcol` and `/tmp` read-only.

## Logs

They go to standard error, so `docker logs` shows them. `VCOL_LOG=info` sets the level.

## Stopping cleanly

`docker stop` asks the program to end. It finishes what it has begun, for `VCOL_GRACE` seconds (8). Docker kills it after 10 seconds: for longer tasks raise both, as `compose.yaml` does. A container that is killed loses nothing that was confirmed.

---

[Back to the overview](README.md)
