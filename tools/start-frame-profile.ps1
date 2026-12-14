# Send one recording request to the dedicated frame profiling build.
param([Parameter(Mandatory)][int]$ClientId,[switch]$WithQueue,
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
if($WithQueue){
    $base=(Get-WinEvent -ListProvider Microsoft-Windows-DxgKrnl).Keywords | Where-Object Name -eq Base
    if(!$base){throw 'DxgKrnl Base keyword unavailable'}
    $session="FENB_Queue_${PID}_$ClientId"
    $trace=Join-Path $dest 'queue'
    $mask='0x'+$base.Value.ToString('x')
}
$created=$false
$signal=[Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,
    "Local\FENB.FrameProfile.$ClientId",[ref]$created)
if(!$created){$signal.Dispose();throw 'A collector is already active'}
$recording=$false
$elapsedMs=0
$attempted=$false
$ready=$false
function Get-FenbThreadTimes {
    $process.Refresh()
    $times=@{}
    foreach($thread in $process.Threads){
        try {$times[$thread.Id]=$thread.TotalProcessorTime.TotalMilliseconds}
        catch [System.ComponentModel.Win32Exception] {continue}
        catch [InvalidOperationException] {continue}
    }
    return $times
}
function Stop-FenbQueueTrace {
    & logman stop $session -ets | Out-Null
    if($LASTEXITCODE){throw "Could not stop ETW session $session"}
}
function Clear-FenbQueueFiles {
    foreach($suffix in '.xml','.etl','.pf'){
        $file="$trace$suffix"
        if(Test-Path -LiteralPath $file -PathType Leaf){Remove-Item -LiteralPath $file}
    }
}
try {
    try {
        if($WithQueue){
            @('Microsoft-Windows-D3D9 0xffffffffffffffff 5',"Microsoft-Windows-DxgKrnl $mask 5") |
                Set-Content -LiteralPath "$trace.pf" -Encoding Ascii
        }
        $timer=[Diagnostics.Stopwatch]::StartNew()
        $null=$signal.Set()
        do {
            Start-Sleep -Milliseconds 500
            if($process.HasExited){throw 'Target exited before the end of the capture'}
            if($WithQueue -and !$attempted -and $timer.Elapsed.TotalSeconds -ge 5){
                $attempted=$true
                & logman start $session -ct perf -pf "$trace.pf" -bs 128 -nb 24 96 -max 128 -f bincirc -o "$trace.etl" -ets | Out-Null
                $recording=$LASTEXITCODE -eq 0
                if(!$recording){Write-Warning 'ETW unavailable. Continuing with internal timers only.'}
                if($recording){$before=Get-FenbThreadTimes}
                $queueStart=$timer.Elapsed.TotalSeconds
            }
            if($recording -and $timer.Elapsed.TotalSeconds-$queueStart -ge 5){
                $after=Get-FenbThreadTimes
                $elapsedMs=($timer.Elapsed.TotalSeconds-$queueStart)*1000
                Stop-FenbQueueTrace
                $recording=$false
                $ready=$true
            }
            $files=@(Get-ChildItem -LiteralPath $root -File -Filter $filter |
                Where-Object { $_.Name -notin $existing -and !$_.LinkType })
            if($timer.Elapsed.TotalSeconds -gt 50){throw 'Capture timed out. Check that the selected client is presenting.'}
        } until($files.Count)
    } finally {
        $null=$signal.Reset()
        $signal.Dispose()
        if($recording){Stop-FenbQueueTrace;$recording=$false;$ready=$true}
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
    if($ready){
        if($elapsedMs -gt 0){
            $cpu=foreach($id in $before.Keys){
                if($after.ContainsKey($id) -and $after[$id] -ge $before[$id]){
                    [pscustomobject]@{tid=$id;cpuMs=$after[$id]-$before[$id];elapsedMs=$elapsedMs}
                }
            }
            $cpu | Export-Csv -LiteralPath "$trace-cpu.csv" -NoTypeInformation
        }
        & tracerpt "$trace.etl" -rts -of XML -o "$trace.xml" -y | Out-Null
        if($LASTEXITCODE){throw 'Could not decode the D3D9 queue trace'}
        node (Join-Path $PSScriptRoot 'analyze-d3d9-queue.mjs') "$trace.xml" $ClientId $trace $raw
        if($LASTEXITCODE){throw 'Queue analysis failed. The internal profile is still available.'}
    }
} finally {
    if($WithQueue -and !$recording){Clear-FenbQueueFiles}
}
