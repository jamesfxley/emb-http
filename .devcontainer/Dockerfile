# SPDX-License-Identifier: MIT
# Development container for emb-http: the Ubuntu release CI runs on, with the
# native tools that `python3 dev.py toolchain install --system` selects for
# house.toml, and clangd for the editor. Python tools are prepared in the
# workspace by `python3 dev.py toolchain install`. Nothing is published.
FROM ubuntu:26.04@sha256:c098726dd9b9733f3e885f8de0ef375206a311b0a317eadc40d347b1115fb944

ARG DEBIAN_FRONTEND=noninteractive

# House needs Python and its venv module to run the install, and certificates
# for its downloads; the gates need git. sudo lets the remote user install a
# tool that a newer House pin declares without rebuilding the image.
RUN apt-get update \
    && apt-get install --yes --no-install-recommends \
        ca-certificates git python3 python3-venv sudo \
    && echo 'ubuntu ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/ubuntu \
    && chmod 0440 /etc/sudoers.d/ubuntu \
    && rm -rf /var/lib/apt/lists/*

# The base image excludes man pages from packages. A package whose postinst
# registers an alternative with a man-page link, as g++ does, then prints an
# update-alternatives warning, and House fails tool preparation on any warning
# in apt-get output. Removing the exclusion keeps those links resolvable.
RUN rm /etc/dpkg/dpkg.cfg.d/excludes

# Build as root, where House runs apt-get without sudo. Only the files the
# install reads are copied, and they are removed afterwards; the workspace is
# mounted at run time. clangd follows House's clang pin. House's install runs
# apt-get update only when a tool is missing, so the clangd step updates again.
WORKDIR /tmp/house-install
COPY house.toml dev.py ./
COPY infra/ ./infra/
RUN python3 dev.py toolchain install --system \
    && clang="$(sed 's/#.*//' infra/config/.clang-version \
        | tr -d '[:space:]')" \
    && [ -n "${clang}" ] \
    && apt-get update \
    && apt-get install --yes --no-install-recommends "clangd-${clang}" \
    && ln -sf "/usr/bin/clangd-${clang}" /usr/local/bin/clangd \
    && cd / \
    && rm -rf /tmp/house-install /var/lib/apt/lists/*

# The base image's user, UID 1000. The label lets the Dev Containers tooling
# remap its UID to the host user's.
LABEL devcontainer.metadata='[{"remoteUser":"ubuntu","updateRemoteUserUID":true}]'
USER ubuntu
