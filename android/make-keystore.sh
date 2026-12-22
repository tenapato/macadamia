#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes the key that signs the app, once. Android only updates an installed app with a version signed by the same key, so keep a copy of the folder.
# The key and its password stay outside the repository, in ~/.android/macadamia; keystore.properties is a link to there (gitignored).
set -euo pipefail
cd -- "$(dirname -- "$0")"
d=$HOME/.android/macadamia
if [[ ! -f $d/keystore.properties ]]; then
    umask 077
    mkdir -p "$d"
    password=$(openssl rand -hex 24)
    PASS=$password "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$d/macadamia.jks" -storetype PKCS12 -alias macadamia -keyalg RSA -keysize 4096 -validity 20000 \
        -dname "CN=Macadamia" -storepass:env PASS -keypass:env PASS 2> /dev/null
    printf 'storeFile=%s\nstorePassword=%s\nkeyAlias=macadamia\nkeyPassword=%s\n' "$d/macadamia.jks" "$password" "$password" > "$d/keystore.properties"
    echo "new signing key in $d: keep a copy of that folder" >&2
fi
ln -sfn "$d/keystore.properties" keystore.properties
