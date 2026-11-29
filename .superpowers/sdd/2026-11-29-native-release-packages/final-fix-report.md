# Final whole-branch review — fix report

Branch: `native-release-packages`
Worktree: `/home/kaan/Projects/msi-gaming-center-linux/.worktrees/native-release-packages`
Base: `48f16e3` (`docs: document prebuilt package installation`)
Scope: one Important issue and seven concrete consistency Minors from the final review. No unrelated restructuring.

## Changes

### Important — fresh-container install validation

`.github/workflows/release.yml`:

- Removed workflow-level `contents: write`; top level is now `permissions: contents: read`.
- `arch`, `deb`, `rpm` are build-only. Removed the same-container install/smoke steps (`Install and smoke test Debian package` at old lines 162-171, `Install and smoke test RPM package` at old lines 237-246). The `pacman -Qlp` package listing stays in the Arch build job as a content check; it is not an install.
- Added `arch-verify`, `deb-verify`, `rpm-verify`. Each `needs` its build job, runs in a fresh minimal container, downloads only that build artifact with `actions/download-artifact@v8`, installs runtime prerequisites plus the built package, and runs all five smoke commands:
  - `arch-verify`: `archlinux:base`, `pacman -Syu --noconfirm qt6-base polkit systemd`, then `pacman -U --noconfirm "$GITHUB_WORKSPACE"/artifacts/arch-package/*.pkg.tar.zst`.
  - `deb-verify`: `debian:bookworm`, `apt-get update`, then `DEBIAN_FRONTEND=noninteractive apt-get install -y "$GITHUB_WORKSPACE"/artifacts/deb-package/*.deb`. No dev packages.
  - `rpm-verify`: `fedora:44`, `dnf install -y "$GITHUB_WORKSPACE"/artifacts/rpm-package/*.rpm`. No dev packages.
  - Smoke commands in all three: `msi-gc model`, `msi-gc fan-curves`, `msi-gc profiles`, `msi-gc games`, `QT_QPA_PLATFORM=offscreen msi-gc-gui --selftest`.
- `publish` now `needs: [arch-verify, deb-verify, rpm-verify]` and carries `permissions: contents: write`. Build/verify jobs have no write permission.
- Preserved: all builds, `sha256sum`/`SHA256SUMS`, `sed` version substitution and `__RELEASE_SHA256__`, `GH_REPO`/`GH_TOKEN`, artifact names `arch-package` / `deb-package` / `rpm-package`, pinning `actions/checkout@v7`, `actions/upload-artifact@v7`, `actions/download-artifact@v8`.

### Minors

1. `permissions` scoped as described above.
2. `app/dist/DISTRIBUTE.md`: new `## Verify` section with `sha256sum -c SHA256SUMS` before `## Install`; install commands unchanged. `README.md`: `SHA256SUMS` named as a release asset and `sha256sum -c SHA256SUMS` placed before installing.
3. Both docs now say the application menu launches `msi-gc-gui`.
4. `scripts/package-stage.sh`: requires and installs `app/packaging/modules-load.d/msi-gc.conf` instead of writing `nct6775` inline; removed the now-redundant `chmod`. Test synthetic tree supplies the new required input.
5. `scripts/tests/tst_packaging.sh`: broad recipe needles match comment-stripped copies; changelog first entry uses `grep -Fq` on `head -n 1`; all `debian/msi-gc.install` source entries are asserted to exist, not only the two binary lines.
6. Plan updated: artifact `msi-gc_<version>_amd64.deb`, changelog `msi-gc (0.1.0)` with no revision, smoke command `msi-gc model`, fresh-container verify jobs, publish job dependency and permission scoping.
7. Runtime deps: `systemd` added to `depends` in `app/packaging/PKGBUILD` and to `Requires` in `app/packaging/rpm/msi-gc.spec`. Debian already declares `udev`.

## Validation commands and outputs

All commands run from the worktree root.

### 1. PyYAML parse

```
$ python3 -c "import yaml; d=yaml.safe_load(open('.github/workflows/release.yml')); print('YAML OK; jobs:', ', '.join(d['jobs']))"
YAML OK; jobs: verify, arch, arch-verify, deb, deb-verify, rpm, rpm-verify, publish
```

### 2. `bash -n` on every `run` block

```
$ python3 - <<'PY'
import yaml, subprocess, tempfile, os
d = yaml.safe_load(open('.github/workflows/release.yml'))
n = 0
for job, spec in d['jobs'].items():
    for i, step in enumerate(spec.get('steps', [])):
        if 'run' in step:
            n += 1
            with tempfile.NamedTemporaryFile('w', suffix='.sh', delete=False) as f:
                f.write(step['run']); p = f.name
            r = subprocess.run(['bash', '-n', p], capture_output=True, text=True)
            print(f"{job}/{i} {step.get('name','(unnamed)')}: bash -n rc={r.returncode}")
            if r.returncode:
                print(r.stderr)
            os.unlink(p)
print(f"checked {n} run blocks")
PY
verify/1 Compare tag version with Cargo.toml: bash -n rc=0
arch/1 Derive release version: bash -n rc=0
arch/2 Install build dependencies: bash -n rc=0
arch/3 Build CLI and GUI: bash -n rc=0
arch/4 Stage payload and create tarball: bash -n rc=0
arch/5 Build Arch package with temporary PKGBUILD: bash -n rc=0
arch-verify/1 Install runtime prerequisites: bash -n rc=0
arch-verify/2 Install package and run smoke tests: bash -n rc=0
deb/1 Derive release version: bash -n rc=0
deb/2 Install build dependencies: bash -n rc=0
deb/3 Install current Rust toolchain: bash -n rc=0
deb/4 Build CLI and GUI: bash -n rc=0
deb/5 Build Debian package from staging source tree: bash -n rc=0
deb-verify/1 Install package and run smoke tests: bash -n rc=0
rpm/1 Derive release version: bash -n rc=0
rpm/2 Install build dependencies: bash -n rc=0
rpm/3 Build CLI and GUI: bash -n rc=0
rpm/4 Stage payload and create tarball: bash -n rc=0
rpm/5 Build RPM package: bash -n rc=0
rpm-verify/1 Install package and run smoke tests: bash -n rc=0
publish/1 Generate SHA256SUMS and create release: bash -n rc=0
checked 21 run blocks
```

### 3. Focused workflow assertions

```
$ python3 - <<'PY'
import yaml
d = yaml.safe_load(open('.github/workflows/release.yml'))
jobs = d['jobs']
smoke = ['msi-gc model', 'msi-gc fan-curves', 'msi-gc profiles', 'msi-gc games',
         'QT_QPA_PLATFORM=offscreen msi-gc-gui --selftest']

assert d['permissions'] == {'contents': 'read'}, d.get('permissions')
assert jobs['publish']['permissions'] == {'contents': 'write'}
assert jobs['publish']['needs'] == ['arch-verify', 'deb-verify', 'rpm-verify'], jobs['publish']['needs']

specs = {
    'arch-verify': ('arch', 'archlinux:base', 'arch-package', 'pacman -U --noconfirm'),
    'deb-verify': ('deb', 'debian:bookworm', 'deb-package', 'apt-get install -y'),
    'rpm-verify': ('rpm', 'fedora:44', 'rpm-package', 'dnf install -y'),
}
for name, (build, container, artifact, install) in specs.items():
    spec = jobs[name]
    assert spec['needs'] == [build], (name, spec['needs'])
    assert spec['container'] == container, (name, spec['container'])
    assert 'permissions' not in spec, name
    steps = spec['steps']
    uses = [(s.get('uses'), s.get('with', {}).get('name')) for s in steps if 'uses' in s]
    assert ('actions/download-artifact@v8', artifact) in uses, (name, uses)
    runs = '\n'.join(s['run'] for s in steps if 'run' in s)
    assert install in runs, (name, install)
    for cmd in smoke:
        assert cmd in runs, (name, cmd)
    print(f'{name}: needs={build}, container={container}, artifact={artifact}, install={install}, 5 smoke commands OK')

for build in ('arch', 'deb', 'rpm'):
    runs = '\n'.join(s['run'] for s in jobs[build]['steps'] if 'run' in s)
    assert 'msi-gc model' not in runs, build
    assert 'msi-gc-gui --selftest' not in runs, build
    assert 'pacman -U' not in runs and 'dnf install -y /tmp' not in runs
    assert 'apt-get install -y /tmp' not in runs
    print(f'{build}: build-only (no install/smoke) OK')

pub = jobs['publish']['steps'][-1]
assert pub['env']['GH_TOKEN'] == '${{ secrets.GITHUB_TOKEN }}', pub['env']
assert pub['env']['GH_REPO'] == '${{ github.repository }}', pub['env']
assert 'sha256sum ./*.pkg.tar.zst ./*.deb ./*.rpm > SHA256SUMS' in pub['run']
assert 'gh release create "$GITHUB_REF_NAME"' in pub['run']
print('publish: GH_TOKEN + GH_REPO present, SHA256SUMS + gh release create intact')

all_uses = [s['uses'] for spec in jobs.values() for s in spec['steps'] if 'uses' in s]
assert 'actions/checkout@v7' in all_uses
assert all_uses.count('actions/upload-artifact@v7') == 3
assert all_uses.count('actions/download-artifact@v8') == 4
assert not [u for u in all_uses if u.startswith('actions/') and not any(p in u for p in ('@v7', '@v8'))], all_uses
print('pins: checkout@v7, upload-artifact@v7 x3, download-artifact@v8 x4 OK')

build_runs = '\n'.join(s['run'] for b in ('arch', 'rpm') for s in jobs[b]['steps'] if 'run' in s)
assert '__RELEASE_SHA256__' in build_runs and 's/0\\.1\\.0/$VERSION/g' in build_runs
print('version substitution and SHA256 token intact')
PY
arch-verify: needs=arch, container=archlinux:base, artifact=arch-package, install=pacman -U --noconfirm, 5 smoke commands OK
deb-verify: needs=deb, container=debian:bookworm, artifact=deb-package, install=apt-get install -y, 5 smoke commands OK
rpm-verify: needs=rpm, container=fedora:44, artifact=rpm-package, install=dnf install -y, 5 smoke commands OK
arch: build-only (no install/smoke) OK
deb: build-only (no install/smoke) OK
rpm: build-only (no install/smoke) OK
publish: GH_TOKEN + GH_REPO present, SHA256SUMS + gh release create intact
pins: checkout@v7, upload-artifact@v7 x3, download-artifact@v8 x4 OK
version substitution and SHA256 token intact
```

### 4. Stale plan/doc wording

```
$ if grep -nE -- '--help|-1_amd64\.deb|msi-gc \(0\.1\.0-1\)' docs/superpowers/plans/2026-11-29-native-release-packages.md README.md app/dist/DISTRIBUTE.md; then echo 'STALE STRINGS FOUND'; exit 1; else echo 'OK: no stale --help, -1_amd64.deb, or msi-gc (0.1.0-1) in plan/docs'; fi
OK: no stale --help, -1_amd64.deb, or msi-gc (0.1.0-1) in plan/docs
```

An earlier run of this grep matched the plan's explanatory sentence `msi-gc --help exits 2`; that sentence was removed so the plan carries no stale help command.

### 5. Full suite on final content

```
$ bash scripts/test-all.sh 2>&1; echo "test-all rc=$?"
==> Gate 1: Checking Rust code formatting (cargo fmt --check)...
✓ Rust code formatting is clean.

==> Gate 2: Running Rust linter (cargo clippy --workspace --all-targets -- -D warnings)...
    Finished `dev` profile [unoptimized + debuginfo] target(s) in 0.06s
✓ Cargo clippy passed with zero warnings.

==> Gate 3: Running all Rust unit & integration tests (cargo test --workspace)...
    Finished `test` profile [unoptimized + debuginfo] target(s) in 0.06s
     Running unittests src/main.rs (target/debug/build/msi-gc/7792292fea440bc4/out/msi_gc-7792292fea440bc4)

running 7 tests
test args::tests::json_output_ignores_writer_errors ... ok
test args::tests::write_json_emits_pretty_json_with_trailing_newline ... ok
test state::tests::hex_string_formats_empty_one_and_many_bytes ... ok
test tests::led_state_parse_roundtrip ... ok
test tests::led_status_format_matches_spec ... ok
test tests::test_args_parsing ... ok
test tests::test_fan_curve_presets_and_custom_serialization ... ok

test result: ok. 7 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

     Running tests/cli_integration.rs (target/debug/build/msi-gc/9eeb276e0fc6c7be/out/cli_integration-9eeb276e0fc6c7be)

running 12 tests
test test_cli_fan_eval ... ok
test test_cli_bad_args_exit_code_2 ... ok
test test_cli_fan_curve_preset ... ok
test test_cli_fan_status_alias ... ok
test test_cli_fan_thermal_safety_refused ... ok
test test_cli_games_json ... ok
test test_cli_led_set_dry_run ... ok
test test_cli_model_command ... ok
test test_cli_model_json ... ok
test test_cli_profiles_json ... ok
test test_cli_fan_curves_json ... ok
test test_cli_sensors_command ... ok

test result: ok. 12 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.01s

     Running unittests src/lib.rs (target/debug/build/msi-gc-core/c99fe22183778e01/out/msi_gc_core-c99fe22183778e01)

running 18 tests
test fanconfig::tests::empty_db_parses ... ok
test model::tests::missing_dir_returns_error ... ok
test fanconfig::tests::rejects_malformed_xml ... ok
test model::tests::non_msi_vendor_detected ... ok
test model::tests::parses_vendor_and_product ... ok
test model::tests::parses_with_board_fallback_when_system_is_generic ... ok
test profiles::tests::parses_vendor_game_list ... ok
test profiles::tests::rejects_malformed_xml ... ok
test profiles::tests::parses_vendor_profiles ... ok
test safety::tests::parses_cap_eff_mask ... ok
test safety::tests::opened_gate_still_requires_root_for_non_root_users ... ok
test safety::tests::parses_euid_not_ruid ... ok
test safety::tests::read_only_gate_blocks_everything ... ok
test sensors::tests::missing_sysfs_yields_empty_without_panic ... ok
test sensors::tests::natural_sort_orders_numeric_labels ... ok
test sensors::tests::scans_temps_and_fans ... ok
test fanconfig::tests::parses_vendor_fixture ... ok
test fanconfig::tests::parses_fan_info_channels ... ok

test result: ok. 18 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

     Running unittests src/lib.rs (target/debug/build/msi-gc-fan/a0df83f9c8fe6b9c/out/msi_gc_fan-a0df83f9c8fe6b9c)

running 9 tests
test tests::duty_percent_to_byte_matches_vendor ... ok
test tests::model_candidates_bridge_dmi_to_vendor_keys ... ok
test tests::interpolates_b908_gaming_curve ... ok
test tests::normalize_curves_to_7_hardware_points ... ok
test tests::parse_custom_points_valid_and_invalid ... ok
test tests::tach_conversions ... ok
test tests::thermal_safety_checks_high_temp_limits ... ok
test tests::validates_curves ... ok
test tests::presets_validate_cleanly ... ok

test result: ok. 9 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

     Running unittests src/lib.rs (target/debug/build/msi-gc-led/9f91f8046bf44f14/out/msi_gc_led-9f91f8046bf44f14)

running 6 tests
test tests::hid_write_prefixes_report_id ... ok
test tests::report_layout_mode1 ... ok
test tests::preamble_matches_re ... ok
test tests::writes_blocked_without_gate ... ok
test tests::report_layout_mode2_inverts ... ok
test tests::scans_uevent_fixtures ... ok

test result: ok. 6 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

     Running unittests src/lib.rs (target/debug/build/msi-gc-superio/9b06ec60ff041e5d/out/msi_gc_superio-c99fe22183778e01/out/msi_gc_superio)

running 18 tests
test tests::color_mapping_matches_re ... ok
test tests::enable_refused_without_gate_before_touching_hardware ... ok
test tests::hardware_lock_acquire_and_release ... ok
test tests::chip_id_combines_bytes ... ok
test tests::led_off_mask_matches_vendor_and104 ... ok
test tests::hdd_led_refused_without_gate ... ok
test tests::led_status_is_rgb_on_and_hdd_logic ... ok
test tests::missing_port_node_is_io_error ... ok
test tests::smartfan_reg_math_matches_vendor ... ok
test tests::led_output_refused_without_gate ... ok
test tests::read_led_status_parses_registers_correctly ... ok
test tests::smartfan_rejects_bad_curves_before_gate ... ok
test tests::sw_control_clears_bit4_only ... ok
test tests::sw_mode_select_matches_vendor_mask ... ok
test tests::sw_output_off_clears_bit3_only ... ok
test tests::sw_output_sets_bit3_only ... ok
test tests::writes_refused_without_gate_before_touching_hardware ... ok
test tests::smartfan_snapshot_reads_fake_port ... ok

test result: ok. 18 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

   Doc-tests msi_gc_core

running 0 tests

test result: ok. 0 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

   Doc-tests msi_gc_fan

running 0 tests

test result: ok. 0 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

   Doc-tests msi_gc_led

running 0 tests

test result: ok. 0 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

   Doc-tests msi_gc_superio

running 0 tests

test result: ok. 0 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

✓ All Rust workspace unit and integration tests passed.

==> Gate 4: Verifying C++ Qt GUI build...
make: Nothing to be done for 'first'.
✓ Qt GUI built cleanly.

==> Gate 5: Running C++ QTest unit test suite...
make: Nothing to be done for 'first'.
********* Start testing of TestGui *********
Config: Using QtTest library 6.12.0, Qt 6.12.0 (x86_64-little_endian-lp64 shared (dynamic) release build; by GCC 16.2.1 20260810), cachyos unknown
PASS   : TestGui::initTestCase()
PASS   : TestGui::testConfigMigration()
PASS   : TestGui::testHiddenStartFlag()
PASS   : TestGui::testStartupSocketName()
PASS   : TestGui::testNotifyRunningInstance()
PASS   : TestGui::testWindowRevealDecision()
PASS   : TestGui::testUnifiedConfigKeys()
PASS   : TestGui::testStartupApplyFailureLogging()
PASS   : TestGui::testToggleSwitchDefaults()
PASS   : TestGui::testToggleSwitchSignals()
PASS   : TestGui::testFanCurveDefaults()
PASS   : TestGui::testFanCurvePresets()
PASS   : TestGui::testFanCurveInterpolation()
PASS   : TestGui::testPointsStringRoundtrip()
PASS   : TestGui::testLiveTempClampAndHide()
PASS   : TestGui::testCurveLineDoubleClickAddsPoint()
PASS   : TestGui::testDoubleClickNearExistingPointAddsPoint()
PASS   : TestGui::testSingleClickDoesNotAddPoint()
PASS   : TestGui::testDoubleClickAwayFromCurveDoesNotAddPoint()
PASS   : TestGui::testDoubleClickAwayFromCurveDoesNotAddPoint()
PASS   : TestGui::testCurveChangeStartsApplyTimer()
PASS   : TestGui::testCurveHitTestDistance()
PASS   : TestGui::testCpuTempFromSensorsJson()
PASS   : TestGui::testFanFromTachJson()
PASS   : TestGui::testPrivilegedInvocationIsNonInteractive()
PASS   : TestGui::testAuthorizationErrorIsDetected()
PASS   : TestGui::testAddAndRemovePoints()
PASS   : TestGui::testLedSwatchMatchesHex()
PASS   : TestGui::testLedDiagnosticsCreatedOnlyWhenLogsEnabled()
PASS   : TestGui::testLedLogViewBoundsStoredLines()
PASS   : TestGui::testLedRefreshWorksWithLogsDisabled()
PASS   : TestGui::testLedEffectButtonsContract()
QWARN  : TestGui::testLedPowerToggleCancelsPendingApply() msi-gc-sudo: toggleRgb: clicked OFF
QWARN  : TestGui::testLedPowerToggleCancelsPendingApply() msi-gc-sudo: run exit=0: superio led set ok
PASS   : TestGui::testLedPowerToggleCancelsPendingApply()
QWARN  : TestGui::testLedExternalSyncRefreshesDedupKey() msi-gc-sudo: applyNow: #ff0000 mode=0 force=0
QWARN  : TestGui::testLedExternalSyncRefreshesDedupKey() msi-gc-sudo: run exit=0: superio led set ok
QWARN  : TestGui::testLedExternalSyncRefreshesDedupKey() msi-gc-sudo: applyNow: #ff0000 mode=0 force=0
QWARN  : TestGui::testLedExternalSyncRefreshesDedupKey() msi-gc-sudo: run exit=0: superio led set ok
PASS   : TestGui::testLedExternalSyncRefreshesDedupKey()
PASS   : TestGui::testLedStatusSyncDoesNotLoopOnOwnWrites()
PASS   : TestGui::testLedExternalConfigChangeReachesTabThroughWatcher()
PASS   : TestGui::testNormalizeLedRgb()
PASS   : TestGui::testSharedLedSettingsRoundtrip()
PASS   : TestGui::testUnchangedLedSettingsDoNotRewriteSharedConfig()
PASS   : TestGui::testFanCurveSettingsRoundtrip()
PASS   : TestGui::testFanTabRestoresSavedCurveWithoutApply()
PASS   : TestGui::testFanTabSavesCurveWhenApplyFails()
PASS   : TestGui::testFanLogViewCreatedOnlyWhenEnabled()
PASS   : TestGui::testFanLogViewBoundsStoredLines()
PASS   : TestGui::testFanActionsWorkWithLogsDisabled()
PASS   : TestGui::testFanTabFlushPersistsBeforeDebounce()
PASS   : TestGui::testFanReplaySettingDefaultAndToggle()
PASS   : TestGui::testMainWindowCreatesLedAndSettingsLazily()
PASS   : TestGui::testMainWindowAccessorsCreateTabsOnDemand()
PASS   : TestGui::testMainWindowLogToggleReachesLazyLedTab()
PASS   : TestGui::testFanProcessesAreCreatedLazily()
PASS   : TestGui::cleanupTestCase()
Totals: 55 passed, 0 failed, 0 skipped, 0 blacklisted, 3643ms
********* Finished testing of TestGui *********
✓ C++ QTest unit test suite passed.

==> Gate 6: Running Qt GUI headless regression selftest...
✓ GUI headless selftest passed.

==> Gate 7: Running Qt GUI headless smoke test...
✓ GUI headless smoke test passed.

==> Gate 8: Running public-release hygiene checks...
public-scrub checks passed
✓ Public-release hygiene checks passed.

==> Gate 9: Non-destructive live CLI verification on host...
Testing 'model' query:
vendor=Micro-Star International Co., Ltd. product=B250 Gaming Nightblade MI3 (MS-B908) msi=true
✓ Model query succeeded.
Testing 'sensors' query:
[acpitz]
  temp temp1 = 27.8C
  temp temp2 = 29.8C
[nvme]
  temp Composite = 41.9C
  temp Sensor 1 = 41.9C
[coretemp]
  temp Core 0 = 49.0C
  temp Core 1 = 50.0C
  temp Core 2 = 50.0C
  temp Core 3 = 50.0C
  temp Package id 0 = 50.0C
[iwlwifi_1]
  temp temp1 = 55.0C
✓ Sensors query succeeded.
Testing 'led status' query:
bus=hid rgb_on=false mode=1 rgb=000000 hdd_on=true
✓ LED status query succeeded.
Testing privileged read-only 'fan tach' query with cached credentials:
fan tach (bank 1, read-only):
  fan0: count=    0 rpm=    0 pwm=153 (60%)
  fan1: count=  849 rpm= 1590 pwm= 26 (10%)
  fan2: count=    0 rpm=    0 pwm=  0 (0%)
  fan3: count=    0 rpm=    0 pwm=  0 (0%)
  fan4: count=    0 rpm=    0 pwm=  0 (0%)
  fan5: count=    0 rpm=    0 pwm=  0 (0%)
  fan6: count=    0 rpm=    0 pwm=  0 (0%)
  fan7: count=    0 rpm=    0 pwm=  0 (0%)
✓ Live fan tach read-only query succeeded.

==> Gate 10: Verifying native package payload and recipes...
Staged msi-gc 0.1.0 payload in /tmp/tmp.9CMs5PiGG2/out
packaging checks passed
✓ Packaging static checks passed.

======================================================
   ALL PRODUCTION-GRADE QUALITY GATES PASSED!        ======================================================
test-all rc=0
```

ANSI colour codes are omitted from the transcript above; test content and ordering are unchanged.

### 6. Final diff scope

```
$ git status --short
 M .github/workflows/release.yml
 M README.md
 M app/dist/DISTRIBUTE.md
 M app/packaging/PKGBUILD
 M app/packaging/rpm/msi-gc.spec
 M docs/superpowers/plans/2026-11-29-native-release-packages.md
 M scripts/package-stage.sh
 M scripts/tests/tst_packaging.sh

$ git diff --stat
 .github/workflows/release.yml                      | 96 +++++++++++++++++-----
 README.md                                          | 12 +--
 app/dist/DISTRIBUTE.md                             | 22 +++--
 app/packaging/PKGBUILD                             |  2 +-
 app/packaging/rpm/msi-gc.spec                      |  2 +-
 .../plans/2026-11-29-native-release-packages.md    | 32 ++++----
 scripts/package-stage.sh                           |  5 +-
 scripts/tests/tst_packaging.sh                     | 16 +++-
 8 files changed, 132 insertions(+), 55 deletions(-)
```

## Concerns / not verified locally

- The workflow was not triggered, no tag was pushed and no release was published, per instruction. Container images were not pulled and no real `pacman -U` / `apt-get install` / `dnf install` was executed locally, so dependency resolution in the three fresh containers remains CI-only evidence.
- `actions/download-artifact@v8` is used as pinned by the task; its runtime availability on the runner is assumed, not exercised here.
- Arch verify installs `systemd` explicitly even when the package already declares it; this matches the task instruction and makes the runtime prerequisite set explicit.
- `arch-verify` runs in `archlinux:base`; JS actions inside container jobs rely on the runner-injected Node runtime, which is also assumed, not exercised here.
- The plan ledger (`progress.md`) is left as the historical record of earlier rulings; the implementation plan file was updated to the final rulings.
