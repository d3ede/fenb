$ErrorActionPreference='Stop'
$root=Join-Path $PSScriptRoot ('../build/mod-update-policy/'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $root | Out-Null
$worker=Join-Path $PSScriptRoot '../tools/update-worker.ps1'
$shell=Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe'
foreach($mode in @('Install','Rollback')) {
    & $shell -NoProfile -ExecutionPolicy Bypass -File $worker -Mode $mode -Root $root -CheckOnly 2>$null
    if(-not $LASTEXITCODE){throw "Check-only worker accepted $mode"}
    if(Get-ChildItem -LiteralPath $root -Force){throw 'Check-only guard changed installation files'}
}
Write-Output 'Modloader update policy rejects install/rollback before filesystem changes'
exit 0
