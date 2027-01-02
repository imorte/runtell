#!/bin/sh
# usage: lint-packages.sh <directory with the Linux packages>
set -eu
directory=$(cd "$1" && pwd)
docker run --rm -i -v "$directory:/files:ro" debian:trixie sh -seu <<'CONTAINER'
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y --no-install-recommends lintian rpm rpmlint >/dev/null

# These upstream packages ship the static executable. Release attestations
# cover both formats, and the RPM has no separate GPG signature.
lintian --allow-root --suppress-tags statically-linked-binary /files/*.deb
cat >/tmp/rpmlintrc <<'END'
addFilter(r"^runtell\.(aarch64|x86_64): E: statically-linked-binary /usr/bin/runtell$")
addFilter(r"^runtell\.(aarch64|x86_64): E: no-signature$")
END
# Debian ships rpmlint with an empty license list and expects bzip2 manuals.
cat >/tmp/runtell.toml <<'END'
ValidLicenses = ["MIT"]
CompressExtension = "gz"
END
rpmlint -c /tmp/runtell.toml -r /tmp/rpmlintrc /files/*.rpm
CONTAINER
