# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# A Linux container image of a game's dedicated server: the executable
# alpha_add_game(<server> SERVER ...) defines, packaged with
# alpha_package_game(<server>) (cmake/AlphaEngineGame.cmake,
# cmake/packaging.cmake), which runs headless, with no window, GPU or audio
# device, on the null graphics backend.
#
# The first stage builds the game's server in Release with no GPU backend
# (ALPHAENGINE_WITH_VULKAN off: a build with none has the null backend
# alone, cmake/features.cmake) and installs its package, the executable
# beside its cooked content; the second is the plain Ubuntu base image with
# that folder, since such an executable links no GPU or windowing library.
# Build it from the game's repository, with the engine inside it (a git
# submodule, say), naming the server's target:
#
#   docker build -f alpha/scripts/server.Dockerfile --build-arg SERVER=MyGameServer -t mygame-server .
#   docker run --rm -p 40404:40404/udp mygame-server
#
# GAME_DIR names the game's directory within the build context, where its
# CMakeLists.txt is (the context's root by default), and CMAKE_ARGS adds
# configure options (-DALPHAENGINE_WITH_AUDIO=OFF, say). The server listens
# where its game asks the network hub to (net.host, network_hub::host): to
# be reached from outside the container it must listen on 0.0.0.0, and the
# run publishes its port, as above, for UDP. Arguments after the image's
# name reach the server (--frames, --headless-frame-rate, ...); it stops on
# docker stop's SIGTERM.

ARG UBUNTU=24.04

FROM ubuntu:${UBUNTU} AS build
# The toolchain, and what the engine's configure asks for on Linux: the
# Vulkan headers and loader, which find_package(Vulkan) requires for the
# shader tools, and the X11 headers SDL's configure looks for, though a
# server opens no window.
RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates cmake g++ git ninja-build python3 \
        libvulkan-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
ARG GAME_DIR=.
ARG SERVER
ARG CMAKE_ARGS=""
RUN test -n "${SERVER}" || { echo "server.Dockerfile: name the server's target with --build-arg SERVER=<target>" >&2; exit 1; }
RUN cmake -S "${GAME_DIR}" -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release -DALPHAENGINE_WITH_VULKAN=OFF ${CMAKE_ARGS} \
    && cmake --build /build --target "${SERVER}" alpha_cook \
    && cmake --install /build --component "${SERVER}" --prefix /opt/server \
    && ln -s "${SERVER}" /opt/server/server

FROM ubuntu:${UBUNTU}
RUN useradd --system --no-create-home --shell /usr/sbin/nologin server
COPY --from=build /opt/server /opt/server
# The engine writes its log, caches and saves under the user's preference
# directory, inside $HOME.
ENV HOME=/tmp
USER server
WORKDIR /opt/server
ENTRYPOINT ["/opt/server/server"]
