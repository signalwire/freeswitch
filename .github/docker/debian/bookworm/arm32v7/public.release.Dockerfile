ARG BUILDER_IMAGE=arm32v7/debian:bookworm-20240513

FROM --platform=linux/arm32 ${BUILDER_IMAGE} AS builder

ARG MAINTAINER_NAME="Andrey Volk"
ARG MAINTAINER_EMAIL="andrey@signalwire.com"

# Credentials
ARG REPO_DOMAIN=freeswitch.signalwire.com
ARG REPO_USERNAME=user

ARG BUILD_NUMBER=42
ARG GIT_SHA=0000000000

ARG DATA_DIR=/data
ARG CODENAME=bookworm
ARG GPG_KEY="/usr/share/keyrings/signalwire-freeswitch-repo.gpg"

MAINTAINER "${MAINTAINER_NAME} <${MAINTAINER_EMAIL}>"

SHELL ["/bin/bash", "-c"]

RUN apt-get -q update && \
    DEBIAN_FRONTEND=noninteractive apt-get -yq install \
        apt-transport-https \
        build-essential \
        ca-certificates \
        cmake \
        curl \
        debhelper \
        devscripts \
        dh-autoreconf \
        dos2unix \
        doxygen \
        git \
        graphviz \
        libglib2.0-dev \
        libssl-dev \
        lsb-release \
        pkg-config \
        wget

RUN update-ca-certificates --fresh

RUN echo "export CODENAME=${CODENAME}" | tee ~/.env && \
    chmod +x ~/.env

RUN . ~/.env && cat <<EOF > /etc/apt/sources.list.d/freeswitch.list
deb [signed-by=${GPG_KEY}] https://${REPO_DOMAIN}/repo/deb/rpi/debian-release ${CODENAME} main
deb-src [signed-by=${GPG_KEY}] https://${REPO_DOMAIN}/repo/deb/rpi/debian-release ${CODENAME} main
EOF

RUN git config --global --add safe.directory '*' \
    && git config --global user.name "${MAINTAINER_NAME}" \
    && git config --global user.email "${MAINTAINER_EMAIL}"

# The package repository. The token is used here, above the COPY, before
# anything of the sources runs. With KEEP_REPO_ACCESS=true the repository
# stays configured for mk-build-deps below, which installs what
# debian/control of the sources asks for. With any other value, which is
# what the build of a pull request from a fork gets, the build dependencies
# of the published sources are installed right here and the access to the
# repository is removed before the sources are copied in, so nothing in
# them can read the token.
ARG KEEP_REPO_ACCESS=false
RUN --mount=type=secret,id=REPO_PASSWORD,required=true \
    sha512sum /run/secrets/REPO_PASSWORD && \
    case "${KEEP_REPO_ACCESS}" in \
        true) \
            printf "machine ${REPO_DOMAIN} "  > /etc/apt/auth.conf && \
            printf "login ${REPO_USERNAME} " >> /etc/apt/auth.conf && \
            printf "password "               >> /etc/apt/auth.conf && \
            cat /run/secrets/REPO_PASSWORD   >> /etc/apt/auth.conf && \
            curl \
                --fail \
                --netrc-file /etc/apt/auth.conf \
                --output ${GPG_KEY} \
                https://${REPO_DOMAIN}/repo/deb/rpi/debian-release/signalwire-freeswitch-repo.gpg && \
            file ${GPG_KEY} \
            ;; \
        *) \
            curl -sSL https://freeswitch.org/fsget | \
                bash -s $(cat /run/secrets/REPO_PASSWORD) release build-dep && \
            rm -f /etc/apt/auth.conf \
                /etc/apt/sources.list.d/freeswitch.list \
                /etc/apt/sources.list.d/freeswitch.sources \
            ;; \
    esac

# Bootstrap and Build
COPY . ${DATA_DIR}
WORKDIR ${DATA_DIR}
RUN echo "export VERSION=$(cat ./build/next-release.txt | tr -d '\n')" | tee -a ~/.env

RUN . ~/.env && ./debian/util.sh prep-create-dsc -a armhf ${CODENAME}

RUN apt-get --quiet update && \
    mk-build-deps \
        --install \
        --remove debian/control \
        --tool "apt-get -o Debug::pkgProblemResolver=yes --yes --no-install-recommends" && \
    apt-get --yes --fix-broken install && \
    rm -f /etc/apt/auth.conf

ENV DEB_BUILD_OPTIONS="parallel=1"
RUN . ~/.env && ./debian/util.sh create-orig -n -v${VERSION}-${BUILD_NUMBER}-${GIT_SHA} -x

RUN . ~/.env && ORIGFILE=$(find ../ -name "freeswitch_*.orig.tar.xz" -type f) \
    && ./debian/util.sh create-dsc -a armhf -z9 ${CODENAME} "$ORIGFILE"

WORKDIR /
RUN dpkg-source -x freeswitch_*.dsc

RUN cd freeswitch-*/ && debuild -S -sa -d -us -uc

RUN cd freeswitch-*/ && debuild -b -us -uc

RUN mkdir OUT && mv -v *.{deb,dsc,changes,tar.*} OUT/.

RUN ls -lah /OUT

# Artifacts image (mandatory part, the resulting image must have a single filesystem layer)
FROM scratch
COPY --from=builder /OUT/ /
