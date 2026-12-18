#!/usr/bin/env bash
# Single entry point for all checks; e4x-modules/tools/project_check.sh.
cd "$(dirname "$0")/.." || exit 1
ENVS="atoms3 atoms3-nobsec atoms3-env4" exec e4x-modules/tools/project_check.sh
