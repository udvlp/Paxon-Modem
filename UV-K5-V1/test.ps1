# Builds the firmware and lets Paxon's 6PACK and PR430 drivers talk to it, in an emulator.
#   ./test.ps1              everything
#   ./test.ps1 sends_afsk   the tests with this in their name
# The modules shared with the UV-K5 V3 have their own tests there. Paxon NT is expected in
# ..\..\Paxon-NT; if it is somewhere else, change the line 'devices' in tests\paxon\Cargo.toml.
param([string]$Name)
$ErrorActionPreference = 'Stop'

& (Join-Path $PSScriptRoot 'build.ps1')
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$rust = Join-Path $PSScriptRoot 'tests\paxon\Cargo.toml'
$filter = @(if ($Name) { $Name })
cargo test --manifest-path $rust --target-dir (Join-Path $PSScriptRoot 'build\paxon') --release -- --nocapture --test-threads=1 @filter
exit $LASTEXITCODE
