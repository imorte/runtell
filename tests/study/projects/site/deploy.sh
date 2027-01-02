#!/bin/sh
# usage: ./deploy.sh [staging|production]
set -eu
target=${1:-staging}
. ./deploy.conf

mkdir -p build
tar -czf build/site.tar.gz -C pages .
sum=$(sha256sum build/site.tar.gz | cut -d' ' -f1)
curl -fsS --max-time 5 -o build/current.json "$REGISTRY/releases/$target/current.json"
curl -fsS --max-time 5 -T build/site.tar.gz "$REGISTRY/releases/$target/$sum.tar.gz"
echo "deployed $sum to $target"
