#!/bin/bash
set -e
# fpp-HinksPixSync install: build the plugin library.
BASEDIR=$(dirname $0)
cd $BASEDIR/..
make "SRCDIR=${SRCDIR:-/opt/fpp/src}"
# fppd opens the sync sockets at startup, so it needs a restart to pick this up.
. ${FPPDIR:-/opt/fpp}/scripts/common
setSetting restartFlag 1
