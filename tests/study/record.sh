#!/bin/sh
# Makes the three reports for watching somebody new, see README.md here. Each is about two real
# runs of a small project in a container: one that works and one that fails for a known reason.
# Needs Docker and access to the npm registry.
# usage: record.sh <Linux archive of a release> <directory for the reports>
set -eu
here=$(cd "$(dirname "$0")" && pwd)
archives=$(cd "$(dirname "$1")" && pwd)
archive=$(basename "$1")
mkdir -p "$2"
out=$(cd "$2" && pwd)

# The full image: Node with npm, Python, make and curl.
docker run --rm --interactive --volume "$archives:/mnt:ro" --volume "$here:/study:ro" \
    --volume "$out:/out" node:22-bookworm sh -s -- "/mnt/$archive" <"$here/inside.sh"
echo "The pages for the participants: $out/report-1.html, report-2.html and report-3.html"
echo "Not for them: $out/answers"
