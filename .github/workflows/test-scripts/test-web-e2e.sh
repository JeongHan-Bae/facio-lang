#!/usr/bin/env bash
set -euo pipefail

project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
export PLAYWRIGHT_BROWSERS_PATH="$project_root/.deps/playwright-browsers"
cd "$project_root/showcase"
exec ./node_modules/.bin/playwright test "$@"
