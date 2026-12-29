/* docker.h: vcol in a container. docker.c is a program of its own, vcol-docker, the main process of the image that the Dockerfile here makes; it is no part of the library.
 *
 *     docker build -f vcol/src/backend/porting/docker/Dockerfile -t vcol .                      in the folder of the repository
 *     docker run --rm -v "$PWD:/data" --user "$(id -u):$(id -g)" vcol head sales.vcol         any command of vcol, on the files of this folder
 *     docker run -d -v data:/data -v sock:/run/vcol vcol serve                                the workers (workers/workport.h), for programs in any language
 *
 * As process 1 it passes signals on and collects ended processes, so docker stop ends a command at once and the service in order: nobody new comes in, what has begun is finished.
 *
 * serve speaks HTTP/1.1 on a socket file, and on a port when it is told to:
 *     POST /work     one task as a JSON object, as VCOL_WORK_START takes it: {"op":"append","path":"/data/sales.vcol","rows":[{"id":7}]}. The answer comes when it is done:
 *                    {"task":1,"op":"append","over":true,"ok":true,"result":{"rows":1}}. "next" has no meaning here. For many tasks at once: many connections
 *     GET /state     VCOL_WORK_STATE
 *     GET /health    200 {"ok":true}, or 503 while it ends. Needs no token
 * A task that failed: "ok":false with "code", "name" and "error", and the status 400 arg, 403 perm, 404 not found, 409 exists conflict fenced, 413 limit, 422 schema data corrupt,
 * 501 unsupported, 503 busy (try again), 507 full, 500 all others. 401: no token, or a wrong one.
 *     curl --unix-socket /run/vcol/vcol.sock http://vcol/work -d '{"op":"count","path":"/data/sales.vcol"}'
 *
 * WHO MAY: a task can read and write every file that the process may. The socket file has mode 0600: the same user only. A port is opened only together with a token (a file, 16 to 512
 * characters; not a variable, because docker inspect shows those), sent as "Authorization: Bearer TOKEN"; then the socket file asks for it too. There is no TLS: the token and the data
 * can be read on the way. Keep the port in a network of Docker, or put a proxy with TLS in front.
 *
 * FILES: the locks of vcol hold between containers on one Linux machine. They do not hold between Docker Desktop (Windows, macOS) and programs outside of it, nor on most network drives:
 * there only one side may change a file. Give every container its own VCOL_LOG_DIR: process numbers begin again in each, and old logs are cleaned up by them. */
#ifndef VCOL_DOCKER_H
#define VCOL_DOCKER_H

#define DK_SOCKET "/run/vcol/vcol.sock"      /* --socket, VCOL_SOCKET */
#define DK_PORT "8265"                       /* --listen [ADDRESS][:PORT], VCOL_LISTEN: a port as well. Only with --token-file, VCOL_TOKEN_FILE */
#define DK_GRACE 8                           /* --grace, VCOL_GRACE: seconds for what has begun. docker stop kills after 10, unless it is told to wait longer (-t, stop_grace_period) */
#define DK_BODY (64u << 20)                  /* a task as text. For more: "from" with a file */
#define DK_HEAD 16384                        /* a request without its body */
#define DK_MANY 64                           /* connections at once */
#define DK_IDLE_MS 60000                     /* a connection without a request, or with one that does not get on */
/* --jobs, VCOL_JOBS: at most so many tasks at once (1 to 64); else as many as the container has room for */

#endif
