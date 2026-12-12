ARG BUILDER_IMAGE=debian:trixie-20250811

FROM ${BUILDER_IMAGE} AS builder

ARG MAINTAINER_NAME="Andrey Volk"
ARG MAINTAINER_EMAIL="andrey@signalwire.com"

ARG DATA_DIR=/data

LABEL org.opencontainers.image.authors="${MAINTAINER_EMAIL}"

SHELL ["/bin/bash", "-c"]

RUN apt-get -q update && \
    DEBIAN_FRONTEND=noninteractive apt-get -yq install \
        autoconf \
        automake \
        build-essential \
        bzip2 \
        ca-certificates \
        devscripts \
        git \
        libtool \
        libtool-bin \
        pkg-config \
        xz-utils \
        zip

RUN git config --global --add safe.directory '*' \
    && git config --global user.name "${MAINTAINER_NAME}" \
    && git config --global user.email "${MAINTAINER_EMAIL}"

# The source archives of the release, as scripts/ci/src_tarball.sh rolls
# them: it works in the directory above the tree and leaves them in src_dist
# there.
COPY . ${DATA_DIR}/src
WORKDIR ${DATA_DIR}/src
RUN ./scripts/ci/src_tarball.sh

# A .md5, .sha1 and .sha256 file next to every archive. An archive the
# script could not make stops the build here.
WORKDIR ${DATA_DIR}/src_dist
RUN for file in *.tar.bz2 *.tar.gz *.tar.xz *.zip; do \
        test -s "${file}" \
        && echo $(md5sum "${file}") > "${file}.md5" \
        && echo $(sha1sum "${file}") > "${file}.sha1" \
        && echo $(sha256sum "${file}") > "${file}.sha256" \
        || exit 1; \
    done

RUN ls -lah

# Artifacts image (mandatory part, the resulting image must have a single filesystem layer)
FROM scratch
COPY --from=builder /data/src_dist/ /
