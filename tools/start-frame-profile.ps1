# Send one recording request to the dedicated frame profiling build.
param([Parameter(Mandatory)][int]$ClientId,
    [string]$ReferenceDll=(Join-Path $PSScriptRoot '../artifacts/frame-profile/FENB.dll'),
    [string]$OutputDirectory=(Join-Path $PSScriptRoot '../artifacts'))
$ErrorActionPreference='Stop'
$process=Get-Process -Id $ClientId
if($process.ProcessName -ne 'Neuz'){throw 'Expected Neuz'}
$root=Split-Path $process.Path
$dll=Join-Path $root 'mods/FENB.dll'
$ini=Join-Path $root 'FENB.ini'
if(!($process.Modules | Where-Object FileName -eq $dll) -or
   (Get-Item -LiteralPath $dll).LastWriteTime -gt $process.StartTime -or
   (Get-FileHash -LiteralPath $dll).Hash -ne (Get-FileHash -LiteralPath $ReferenceDll).Hash){
    throw 'The target did not load the expected frame profile DLL at launch.'
}
$hash=(Get-FileHash -LiteralPath $ini).Hash
$dest=Join-Path $OutputDirectory ("frames-$ClientId-"+(Get-Date -Format yyyyMMdd-HHmmssfff))
New-Item -ItemType Directory -Path $dest | Out-Null
$filter="FENB-frame-$ClientId-*.csv"
$existing=@(Get-ChildItem -LiteralPath $root -File -Filter $filter | ForEach-Object Name)
$created=$false
$signal=[Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,
    "Local\FENB.FrameProfile.$ClientId",[ref]$created)
if(!$created){$signal.Dispose();throw 'A collector is already active'}
try {
    $timer=[Diagnostics.Stopwatch]::StartNew()
    $null=$signal.Set()
    do {
        Start-Sleep -Milliseconds 500
        if($process.HasExited){throw 'Target exited before the end of the capture'}
        $files=@(Get-ChildItem -LiteralPath $root -File -Filter $filter |
            Where-Object { $_.Name -notin $existing -and !$_.LinkType })
        if($timer.Elapsed.TotalSeconds -gt 50){throw 'Capture timed out. Check that the selected client is presenting.'}
    } until($files.Count)
} finally {
    $null=$signal.Reset()
    $signal.Dispose()
}
if($files.Count -ne 1 -or $files[0].Length -gt 16MB){throw 'Unexpected capture output'}
$raw=Join-Path $dest 'frames.csv'
Copy-Item -LiteralPath $files[0].FullName -Destination $raw
$summary=Join-Path $dest 'summary.json'
node (Join-Path $PSScriptRoot 'analyze-frame-profile.mjs') $raw $summary
if($LASTEXITCODE){throw 'Capture validation failed'}
$report=Get-Content -LiteralPath $summary -Raw | ConvertFrom-Json
if($report.pid -ne $ClientId -or $hash -ne (Get-FileHash -LiteralPath $ini).Hash){
    throw 'Client identity or settings changed. Keep this recording out of comparisons.'
}
if(!($report.sets | Where-Object { $_.regular.seconds -ge 10 -and $_.regular.objects -gt 0 })){
    Write-Warning 'No stable world sample with verified object list boundaries.'
}
Write-Output "Frame profile saved to $dest"
