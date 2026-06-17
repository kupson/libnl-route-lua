#!/bin/sh
set -eu

trap 'make -C src clean >/dev/null 2>&1 || true' EXIT INT HUP TERM

make -C src clean
make -C src \
	CPPFLAGS="$(pkg-config --cflags lua5.1 libnl-3.0 libnl-route-3.0)" \
	CFLAGS="-Wall -Wextra -std=gnu99 -fPIC" \
	LDLIBS="$(pkg-config --libs lua5.1 libnl-3.0 libnl-route-3.0)"
LUA_CPATH="/work/src/?.so;;" busted --lua=lua5.1 tests
