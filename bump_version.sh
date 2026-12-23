#!/usr/bin/env bash

if [ -z "$1" ]; then
  echo "Usage: $0 <new-version>"
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
pushd "$SCRIPT_DIR" >/dev/null
trap 'popd >/dev/null' EXIT

VERSION="$1"                 # 39.03
VERSION_RC="${VERSION//./,}" # 39,03
VERSION_RC="${VERSION_RC//,0/,}" # 39,3 (don't start a group with 0 (octal))
VERSION_CL="${VERSION//./_}" # 39_03
LASTDATE="$(TZ=UTC date +%Y-%m-%d)"

if sed --version 2>/dev/null | grep -q "GNU"; then
  SEDCMD=("sed" "-E" "-i")
else
  SEDCMD=("sed" "-Ei" "")
fi

# only the identity of the game, not the versions of its dependencies
"${SEDCMD[@]}" "/name=\"neomod\"/,/version=/s/version=\"[0-9]+\.[0-9]+\.0\.0\"/version=\"$VERSION.0.0\"/" assets/neomod.manifest

"${SEDCMD[@]}" "s/[0-9]+,[0-9]+,0,0/$VERSION_RC,0,0/g" assets/resource.rc
"${SEDCMD[@]}" "s/(\"FileVersion\", \")[0-9]+\.[0-9]+\.0\.0/\1$VERSION.0.0/" assets/resource.rc
"${SEDCMD[@]}" "s/(\"ProductVersion\", \")[0-9]+\.[0-9]+/\1$VERSION/" assets/resource.rc

"${SEDCMD[@]}" "2s/[0-9]+\.[0-9]+/$VERSION/" cmake-win/src/CMakeLists.txt

"${SEDCMD[@]}" "2s/[0-9]+\.[0-9]+/$VERSION/" configure.ac
autoconf

# update previous version
"${SEDCMD[@]}" "s|(.*\.title = .*)(\" CHANGELOG_TIMESTAMP \")(.*)|\1$LASTDATE\3|" src/App/Neomod/AboutScreen.cpp

"${SEDCMD[@]}" "/std::vector<CHANGELOG> changelogs;/a\\
\\
    CHANGELOG v$VERSION_CL;\\
    v$VERSION_CL.title = \"$VERSION (\" CHANGELOG_TIMESTAMP \")\";\\
    v$VERSION_CL.changes = {\\
        R\"()\",\\
    };\\
    changelogs.push_back(std::move(v$VERSION_CL));" src/App/Neomod/AboutScreen.cpp
