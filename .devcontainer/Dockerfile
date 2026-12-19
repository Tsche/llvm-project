FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential ca-certificates clang clangd clang-format cmake curl \
    gdb git lld ninja-build nodejs npm python3 python3-venv \
    libedit-dev libxml2-dev zlib1g-dev libzstd-dev \
    && rm -rf /var/lib/apt/lists/*

# Keep CMake new enough for the upcoming LLVM minimum, without modifying
# Ubuntu's system Python environment.
RUN python3 -m venv /opt/llvm-tools \
    && /opt/llvm-tools/bin/pip install --no-cache-dir cmake==3.31.6
ENV PATH="/opt/llvm-tools/bin:${PATH}"

# Install extension tooling while creating the image, including the language
# service (tsserver) and declarations for our minimum VS Code/Node APIs.
COPY typescript/package.json typescript/package-lock.json /opt/constexpr-typescript/
RUN npm ci --prefix /opt/constexpr-typescript --ignore-scripts --no-audit --no-fund
ENV PATH="/opt/constexpr-typescript/node_modules/.bin:${PATH}"

# Ubuntu 24.04 already provides an unprivileged user with UID 1000.
RUN usermod --login vscode --home /home/vscode --move-home ubuntu
USER vscode
WORKDIR /workspaces/llvm2
