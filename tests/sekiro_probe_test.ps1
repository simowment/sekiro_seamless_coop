param([Parameter(Mandatory = $true)][string]$ProbeScript)

$ErrorActionPreference = "Stop"
$temporaryDirectory = Join-Path ([System.IO.Path]::GetTempPath()) ("sekiro-probe-" + [Guid]::NewGuid())

try {
    New-Item -ItemType Directory -Path $temporaryDirectory | Out-Null
    Copy-Item -LiteralPath $env:ComSpec -Destination (Join-Path $temporaryDirectory "sekiro.exe")
    $output = & powershell -NoProfile -File $ProbeScript -GameDirectory $temporaryDirectory `
        -Mode fingerprint
    if ($LASTEXITCODE -ne 0) { throw "fingerprint probe exited with $LASTEXITCODE" }
    $result = ($output -join [Environment]::NewLine) | ConvertFrom-Json
    if ($result.schema -ne "sekiro-coop-game-probe") { throw "unexpected probe schema" }
    if ($result.fingerprint.machine -ne "AMD64") { throw "expected an AMD64 fingerprint" }
    if ($result.fingerprint.sha256 -notmatch "^[0-9a-f]{64}$") { throw "invalid SHA-256" }
} finally {
    Remove-Item -LiteralPath $temporaryDirectory -Recurse -Force -ErrorAction SilentlyContinue
}
