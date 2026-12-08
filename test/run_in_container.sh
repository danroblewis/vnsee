#!/bin/sh
# Run the Paper Pro build in the SDK container against the test servers.
# Usage: run_in_container.sh OUTNAME [ENV=VAL ...] -- [vnsee args]
cd "$(dirname "$0")/.."
OUT=$1; shift
docker run --rm --platform linux/arm64 -v rmpp-sdk:/opt/sdk -v "$PWD":/work -w /work \
  --add-host=host.docker.internal:host-gateway -e OUT=/work/test/$OUT.png "$@" rmweb-sdk bash -c '
  S=/opt/sdk/3.29/sysroots/cortexa53-crypto-remarkable-linux
  python3 test/fake_qtfb.py > test/$(basename $OUT .png).qtfb.log 2>&1 &
  sleep 1
  mkdir -p /home/root/.config/vnsee
  [ -n "$PW" ] && printf "%s\n" "$PW" > /home/root/.config/vnsee/password
  QTFB_KEY=1 timeout ${T:-20} $S/lib/ld-linux-aarch64.so.1 --library-path $S/usr/lib:$S/lib build-ferrari/dist/vnsee/vnsee $ARGS
  echo "exit $?"
  sleep 1
'
