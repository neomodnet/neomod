#!/usr/bin/env bash

BIN="${BIN:-"/opt/msvc/bin/x64"}"

export PATH="${BIN}:${PATH}"

ENV="$(command -v msvcenv.sh)"
if [ ! -f "$ENV" ]; then
	printf '%s' "$ENV doesn't exist, install msvc headers and set BIN" && exit 1
else
	export INCLUDE="$(bash -c ". $ENV && /bin/echo \"\$INCLUDE\"" | sed s/z://g | sed 's/\\/\//g')"
	export LIB="$(bash -c ". $ENV && /bin/echo \"\$LIB\"" | sed s/z://g | sed 's/\\/\//g')"
	export TARGET_TRIPLE=x86_64-windows-msvc
fi

if [[ "${1:-}" = *debug* ]]; then BUILD_TYPE="Debug"; fi

BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}"

BUILD_DIR=$PWD/build-msvc-"${BUILD_TYPE}"
INSTALL_DIR=$PWD/dist-msvc-"${BUILD_TYPE}"

export CC=cl CXX=cl

WINE="${WINE:-wine}"
WINESERVER="${WINESERVER:-wineserver}"

export WINEPREFIX=$PWD/.winepfx

# mkdir -p "$WINEPREFIX/dosdevices/" # shorten paths
# ln -s "$(realpath "$PWD"/../)" "$WINEPREFIX/dosdevices/d:" 2>/dev/null

exit_cleanup() {
	$WINESERVER -k9
	# these just stay alive forever as zombies due to a known wine bug w/ MSVC and parallel jobs :/
	pkill -9 -f '\.exe'
}

doit() {
	$WINESERVER -k # kill a potential old server
	$WINESERVER -p # start a new server
	$WINE wineboot # run a process to start up all background wine processes

	# configuring also builds the dependencies
	mkdir -p "$INSTALL_DIR" "$BUILD_DIR" &&
		CMAKE_BUILD_PARALLEL_LEVEL="$(nproc)" cmake -S . -B "$BUILD_DIR" -G "Unix Makefiles" \
			-DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
			-DCMAKE_C_OUTPUT_EXTENSION=obj \
			-DCMAKE_CXX_OUTPUT_EXTENSION=obj \
			-DCMAKE_C_COMPILER="cl" \
			-DCMAKE_CXX_COMPILER="cl" \
			-DCMAKE_HOST_SYSTEM_PROCESSOR=AMD64 -DCMAKE_INSTALL_PREFIX="$INSTALL_DIR" &&
		cmake --build "$BUILD_DIR" --parallel "$(nproc)" &&
		cmake --install "$BUILD_DIR"
}

trap exit_cleanup EXIT

doit || true

exit_cleanup
