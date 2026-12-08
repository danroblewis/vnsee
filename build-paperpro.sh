#!/bin/sh
# Build VNSee for the Paper Pro with the official SDK (3.29.1.0) in an arm64 container
# (volume rmpp-sdk, image rmweb-sdk), as ~/remarkable/src/texreader/build.sh does.
set -eu
cd "$(dirname "$0")"
docker run --rm --platform linux/arm64 -v rmpp-sdk:/opt/sdk -v "$PWD":/work -w /work rmweb-sdk bash -c '
  set -e
  . /opt/sdk/3.29/environment-setup-cortexa53-crypto-remarkable-linux
  cmake -S . -B build-ferrari -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build build-ferrari -j"$(nproc)"
  $STRIP build-ferrari/dist/vnsee/vnsee
'
ls -l build-ferrari/dist/vnsee/vnsee
