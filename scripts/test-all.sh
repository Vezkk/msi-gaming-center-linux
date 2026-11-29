#!/usr/bin/env bash
# scripts/test-all.sh — Complete quality gate and test runner for MSI Gaming Center Linux.
#
# Runs all checks across Rust crates and C++ Qt GUI/Tray:
# 1. Cargo fmt check
# 2. Cargo clippy with -D warnings on all targets
# 3. Cargo test workspace (all 69+ tests across 5 crates)
# 4. Qt GUI & Tray build verification (-Wall -Wextra -Wpedantic)
# 5. QTest GUI unit test execution (app/gui/tests/tst_gui)
# 6. Qt GUI headless selftest (--selftest)
# 7. Qt GUI headless smoke test (--smoke)
# 8. Public-release hygiene checks (personal paths, RE dumps, identity, license)
# 9. Non-destructive live CLI verification (model, sensors, led status, fan tach)
# 10. Native package payload staging and recipe static checks
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
APP="$ROOT/app"
QMAKE="$(command -v qmake6 || command -v qmake || true)"
DEV_ASKPASS="$ROOT/scripts/dev-askpass.sh"

GREEN='\033[0;32m'
BLUE='\033[0;34m'
RED='\033[0;31m'
NC='\033[0m'

step() {
    printf "\n${BLUE}==> %s${NC}\n" "$*"
}

pass() {
    printf "${GREEN}✓ %s${NC}\n" "$*"
}

fail() {
    printf "${RED}✗ %s${NC}\n" "$*" >&2
    exit 1
}

step "Gate 1: Checking Rust code formatting (cargo fmt --check)..."
(cd "$APP" && cargo fmt -- --check) || fail "Rust code formatting check failed! Run 'cargo fmt' to fix."
pass "Rust code formatting is clean."

step "Gate 2: Running Rust linter (cargo clippy --workspace --all-targets -- -D warnings)..."
(cd "$APP" && cargo clippy --workspace --all-targets -- -D warnings) || fail "Cargo clippy reported warnings or errors!"
pass "Cargo clippy passed with zero warnings."

step "Gate 3: Running all Rust unit & integration tests (cargo test --workspace)..."
(cd "$APP" && cargo test --workspace) || fail "Cargo tests failed!"
pass "All Rust workspace unit and integration tests passed."

step "Gate 4: Verifying C++ Qt GUI build..."
[ -n "$QMAKE" ] || fail "qmake/qmake6 not found on system."

mkdir -p "$APP/gui/build"
(cd "$APP/gui/build" && "$QMAKE" ../msi-gc-gui.pro && make -j"$(nproc)") || fail "Qt GUI build failed!"
pass "Qt GUI built cleanly."

step "Gate 5: Running C++ QTest unit test suite..."
mkdir -p "$APP/gui/tests"
(cd "$APP/gui/tests" && "$QMAKE" tests.pro && make -j"$(nproc)" && ./tst_gui) || fail "C++ QTest suite failed!"
pass "C++ QTest unit test suite passed."

step "Gate 6: Running Qt GUI headless regression selftest..."
QT_QPA_PLATFORM=offscreen "$APP/gui/build/msi-gc-gui" --selftest || fail "GUI selftest failed!"
pass "GUI headless selftest passed."

step "Gate 7: Running Qt GUI headless smoke test..."
QT_QPA_PLATFORM=offscreen "$APP/gui/build/msi-gc-gui" --smoke || fail "GUI smoke test failed!"
pass "GUI headless smoke test passed."

step "Gate 8: Running public-release hygiene checks..."
bash "$ROOT/scripts/tests/tst_public_scrub.sh" || fail "Public-release hygiene checks failed!"
pass "Public-release hygiene checks passed."

step "Gate 9: Non-destructive live CLI verification on host..."
CLI_BIN="$APP/target/release/msi-gc"
if [ ! -x "$CLI_BIN" ]; then
    (cd "$APP" && cargo build --release)
fi

printf "Testing 'model' query:\n"
"$CLI_BIN" model
pass "Model query succeeded."

printf "Testing 'sensors' query:\n"
"$CLI_BIN" sensors
pass "Sensors query succeeded."

printf "Testing 'led status' query:\n"
"$CLI_BIN" led status
pass "LED status query succeeded."

if [ -x "$DEV_ASKPASS" ] && "$ROOT/scripts/dev-auth.sh" --get >/dev/null 2>&1; then
    printf "Testing privileged read-only 'fan tach' query with cached credentials:\n"
    SUDO_ASKPASS="$DEV_ASKPASS" sudo -A "$CLI_BIN" fan tach
    pass "Live fan tach read-only query succeeded."
else
    printf "Skipping privileged 'fan tach' check (no cached credentials or root access).\n"
fi

step "Gate 10: Verifying native package payload and recipes..."
bash "$ROOT/scripts/tests/tst_packaging.sh" || fail "Packaging static checks failed!"
pass "Packaging static checks passed."

printf "\n${GREEN}======================================================${NC}\n"
printf "${GREEN}   ALL PRODUCTION-GRADE QUALITY GATES PASSED!        ${NC}\n"
printf "${GREEN}======================================================${NC}\n"
