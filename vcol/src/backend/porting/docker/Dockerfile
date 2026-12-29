# vcol in a container; docker.h says how it is used. From the folder of the repository:
#   docker build -f vcol/src/backend/porting/docker/Dockerfile -t vcol .
# For ARM64 as well: docker buildx build --platform linux/amd64,linux/arm64 ..
# Graphics cards: NVIDIA needs nothing more here (docker run --gpus all); AMD: --build-arg CARD=vulkan, and docker run --device /dev/dri

# the Rust of Debian (1.85) is too old for the packages of the seal (1.89); same Debian as below, so the same C library
FROM rust:1-slim-trixie AS build
RUN apt-get update && apt-get install -y --no-install-recommends gcc make libc6-dev ca-certificates zlib1g-dev libzstd-dev libssl-dev
COPY vcol/Makefile /src/vcol/Makefile
COPY vcol/src/backend /src/vcol/src/backend
RUN make -j3 -f /src/vcol/Makefile B=/out cli vcol-docker && strip /out/vcol /out/vcol-docker

FROM debian:trixie-slim
ARG CARD=
RUN apt-get update \
 && apt-get install -y --no-install-recommends zlib1g libzstd1 libssl3t64 libgcc-s1 $(test "$CARD" != vulkan || echo libvulkan1 mesa-vulkan-drivers) \
 && rm -rf /var/lib/apt/lists/* \
 && mkdir -p /data /run/vcol && chown 10001:10001 /data /run/vcol && chmod 700 /run/vcol
COPY --from=build /out/vcol /out/vcol-docker /usr/local/bin/
COPY LICENSE NOTICE /usr/share/doc/vcol/
USER 10001:10001
WORKDIR /data
# no HEALTHCHECK here: a single command, such as a long import, would count as ill. compose.yaml has it for serve
STOPSIGNAL SIGTERM
ENTRYPOINT ["vcol-docker"]
CMD ["help"]
