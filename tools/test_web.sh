#!/usr/bin/env bash
# Layout tests for the web UI (web/index.html) in headless Chromium.
# First run: (cd test/web && npm ci && npx playwright install chromium)
set -euo pipefail
cd "$(dirname "$0")/../test/web"
node --test layout.test.cjs
