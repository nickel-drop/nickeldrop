# Builds nickeldrop for Kobo e-readers (32-bit ARM, Linux, no C libraries) into dist\.
# Needs Go (https://go.dev/dl/). On Linux or macOS: sh build.sh
$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "nickeldrop")
$env:GOOS = "linux"; $env:GOARCH = "arm"; $env:GOARM = "7"; $env:CGO_ENABLED = "0"
$dist = Join-Path $PSScriptRoot "dist"
New-Item -ItemType Directory -Force $dist | Out-Null
go build -trimpath -ldflags="-s -w" -o (Join-Path $dist "nickeldrop") .
if ($LASTEXITCODE -ne 0) { throw "go build failed" }
Write-Host "Built $(Join-Path $dist 'nickeldrop')"
