# Builds the firmware inside the builder image (Dockerfile.builder). scripts/docker-build.sh runs both steps:
#   docker build -f docker/Dockerfile.builder -t odelic-builder .
#   docker build --build-arg BOARD=xiao_esp32c5 --output dist .

ARG BUILDER_IMAGE=odelic-builder
FROM ${BUILDER_IMAGE} AS build
# BOARD: a preset in config/boards/, or "all". OPTIONS: space separated NAME=value build settings.
ARG BOARD=xiao_esp32c5
ARG OPTIONS=""
# VERSION: the firmware version; empty uses version.txt.
ARG VERSION=""
ENV ODELIC_VERSION=${VERSION}
WORKDIR /project
COPY . .
# A Windows checkout may have CRLF line endings, which the shell and Kconfig cannot read.
RUN sed -i 's/\r$//' scripts/*.sh sdkconfig.defaults config/boards/*.defaults config/sdkconfig*.defaults config/partitions*.csv
# ccache is already on in ESP-IDF. Its cache lives in a Docker cache volume, which outlives the build, so a repeat
# build (and a second board of the same chip) recompiles only what changed. BASEDIR and NOHASHDIR make the hashes
# independent of the build/<board> directory.
ENV CCACHE_DIR=/ccache CCACHE_BASEDIR=/project CCACHE_NOHASHDIR=1 CCACHE_MAXSIZE=5G
RUN --mount=type=cache,target=/ccache \
    ["/bin/bash", "-c", ". $IDF_PATH/export.sh && . $ESP_MATTER_PATH/export.sh && bash scripts/docker-entry.sh && ccache -s"]

# Only the firmware files, which --output copies to the host.
FROM scratch AS artifacts
COPY --from=build /project/dist/ /
