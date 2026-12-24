#!/bin/bash
# Clones psyz (MIT) at the commit this port was written against, into
# ports/nds/psyz (gitignored). Its libgte, square root and two of its
# decompiled Psy-Q objects (ratan2, rand) are compiled into the DS build.
set -e
cd "$(dirname "$0")/.."
PIN=eca5239c2405b2c30851caf818bdc6687a682b0b
if [ ! -d psyz/.git ]; then git clone -q https://github.com/Xeeynamo/psyz psyz; fi
git -C psyz fetch -q origin "$PIN" 2>/dev/null || true
git -C psyz checkout -q "$PIN"
for P in patches/*.patch; do
  git -C psyz apply --check "../$P" 2>/dev/null && git -C psyz apply "../$P" && echo "applied $P"
done
echo "psyz at $(git -C psyz rev-parse --short HEAD)"
