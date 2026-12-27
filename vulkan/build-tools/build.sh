#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
python3 -B build-tools/build.py
