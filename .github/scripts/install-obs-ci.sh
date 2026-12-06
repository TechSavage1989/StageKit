#!/usr/bin/env bash
# Installs the checksum-pinned official OBS 32.2.2 Ubuntu 24.04 package and the
# test dependencies used by the core checks and the nightly full tests.
set -euo pipefail
obs_deb="${RUNNER_TEMP:-/tmp}/OBS-Studio-32.2.2-Ubuntu-24.04-x86_64.deb"
curl --fail --location --retry 3 --retry-delay 2 --retry-max-time 180 --connect-timeout 15 --max-time 180 \
  --output "$obs_deb" \
  https://github.com/obsproject/obs-studio/releases/download/32.2.2/OBS-Studio-32.2.2-Ubuntu-24.04-x86_64.deb
printf '%s  %s\n' b6557ca2059287210332accc94c267094050489cffffc5c832e746e3a418dab0 "$obs_deb" | sha256sum --check --strict
sudo apt-get -o Acquire::Retries=3 -o APT::Update::Error-Mode=any update -qq
sudo apt-get -o Acquire::Retries=3 install -y "$obs_deb" libsimde-dev qt6-base-dev qt6-base-private-dev qt6-svg-dev gdb libcurl4-openssl-dev ninja-build xvfb xauth libgl1-mesa-dri python3-pil
sudo ldconfig
test "$(dpkg-query -W -f='${Version}' obs-studio)" = 32.2.2
test "$(pkg-config --modversion libobs)" = 32.2.2
# The official package uses /usr/local; the headless fixtures use the PPA module paths.
# Only add the aliases where nothing is installed yet.
sudo mkdir -p /usr/share/obs
[ -e /usr/lib/x86_64-linux-gnu/obs-plugins ] || sudo ln -sT /usr/local/lib/x86_64-linux-gnu/obs-plugins /usr/lib/x86_64-linux-gnu/obs-plugins
[ -e /usr/share/obs/obs-plugins ] || sudo ln -sT /usr/local/share/obs/obs-plugins /usr/share/obs/obs-plugins
