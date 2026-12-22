FROM ubuntu:24.04

ARG DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates \
        dbus-x11 \
        ffmpeg \
        flatpak \
        imagemagick \
        pulseaudio \
        xauth \
        xvfb \
    && rm -rf /var/lib/apt/lists/*

RUN flatpak remote-add --if-not-exists --system \
        flathub https://flathub.org/repo/flathub.flatpakrepo \
    && flatpak install --system --noninteractive -y \
        flathub org.DolphinEmu.dolphin-emu

RUN useradd --create-home --uid 1001 --groups audio,video runner

USER runner
ENV HOME=/home/runner
WORKDIR /workspace
