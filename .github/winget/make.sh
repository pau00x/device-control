#!/bin/sh
# Fills in the winget manifests: make.sh <version> <sha256 of DeviceControl-Setup.exe> <output folder>
set -e
mkdir -p "$3"
hash=$(printf %s "$2" | tr a-f A-F)
for file in "$(dirname "$0")"/*.yaml; do
  sed -e "s/{{VERSION}}/$1/g" -e "s/{{SHA256}}/$hash/g" "$file" > "$3/$(basename "$file")"
done
