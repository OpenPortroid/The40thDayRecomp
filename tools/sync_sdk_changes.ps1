# Copies the SDK files changed for this game (sdk\ working tree vs. the base commit)
# into sdk_changes\files, keeping their paths. Run after editing the SDK.
#   powershell -ExecutionPolicy Bypass -File tools\sync_sdk_changes.ps1
param(
  [string]$Sdk = (Join-Path $PSScriptRoot "..\sdk"),
  [string]$Base = "1406e1b",
  [string]$Out = (Join-Path $PSScriptRoot "..\sdk_changes\files")
)
$ErrorActionPreference = "Stop"
$files = git -C $Sdk diff --name-only --diff-filter=AM $Base
$files += git -C $Sdk ls-files --others --exclude-standard src include
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
foreach ($f in $files | Sort-Object -Unique) {
  $dst = Join-Path $Out $f
  New-Item -ItemType Directory -Force (Split-Path $dst) | Out-Null
  Copy-Item (Join-Path $Sdk $f) $dst
  Write-Host $f
}
$deleted = git -C $Sdk diff --name-only --diff-filter=D $Base
if ($deleted) { Write-Warning "Deleted here (not handled by apply.ps1): $deleted" }
