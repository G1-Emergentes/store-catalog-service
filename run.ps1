$ErrorActionPreference = 'Stop'
$config = Join-Path $PSScriptRoot '.env'
if (Test-Path -LiteralPath $config) {
    foreach ($line in Get-Content -LiteralPath $config) {
        if ($line -match '^\s*([A-Z_][A-Z0-9_]*)=(.+)$') {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2].Trim(), 'Process')
        }
    }
}
$executable = Join-Path $PSScriptRoot 'out/build/x64-debug/store-catalog-service.exe'
if (-not (Test-Path -LiteralPath $executable)) {
    throw 'Build the x64-debug preset first. See README.md.'
}
& $executable
exit $LASTEXITCODE
