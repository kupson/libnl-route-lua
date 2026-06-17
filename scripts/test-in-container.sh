#!/bin/sh
set -eu

trap 'make -C src clean >/dev/null 2>&1 || true' EXIT INT HUP TERM

make -C src clean
make -C src \
	LUA_CFLAGS="$(pkg-config --cflags lua5.1)" \
	LUA_LIBS="$(pkg-config --libs lua5.1)" \
	LIBNL_CFLAGS="$(pkg-config --cflags libnl-3.0 libnl-route-3.0)" \
	LIBNL_LIBS="$(pkg-config --libs libnl-3.0 libnl-route-3.0)" \
	CFLAGS="-Wall -Wextra -std=gnu99 -fPIC"
LUA_CPATH="/work/src/?.so;;" busted --lua=lua5.1 tests
