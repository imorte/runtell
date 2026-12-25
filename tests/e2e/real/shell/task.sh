#!/bin/sh
set -e
mkdir made
cat input.txt > made/output.txt
mv made/output.txt made/moved.txt
ls made
rm made/moved.txt
(cd made && echo hello > inner.txt)
exit 3
