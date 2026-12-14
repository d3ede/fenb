# No activation, input, INI writes or code injection. Requires the opt-in profile DLL.
param([Parameter(Mandatory)][int]$ClientId,
    [string]$ReferenceDll=(Join-Path $PSScriptRoot '../artifacts/pose-profile/FENB.dll'),
    [string]$OutputDirectory=(Join-Path $PSScriptRoot '../artifacts'))
$ErrorActionPreference='Stop'
$process=Get-Process -Id $ClientId
if($process.ProcessName -ne 'Neuz'){throw 'Expected Neuz'}
$root=Split-Path $process.Path
$dll=Join-Path $root 'mods/FENB.dll'
if(!($process.Modules | Where-Object FileName -eq $dll) -or
   (Get-Item $dll).LastWriteTime -gt $process.StartTime -or
   (Get-FileHash $dll).Hash -ne (Get-FileHash $ReferenceDll).Hash){
    throw 'Expected the selected pose profiling DLL loaded at launch'
}
$ini=Join-Path $root 'FENB.ini'
if(Select-String -LiteralPath $ini -Pattern '^multithreaded_animation=1$' -Quiet){
    throw 'This collector requires the saved switch to be off'
}
$stamp=(Get-FileHash $ini).Hash
$dest=Join-Path $OutputDirectory ("pose-$ClientId-"+(Get-Date -Format yyyyMMdd-HHmmss))
New-Item -ItemType Directory -Path $dest | Out-Null
$log=Join-Path $root 'FENB.log'
$raw=Join-Path $dest 'pose-rows.csv'
$offset=if(Test-Path $log){(Get-Item $log).Length}else{0L}
$created=$false
$signal=[Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,
    "Local\FENB.PoseProfile.$ClientId",[ref]$created)
if(!$created){$signal.Dispose();throw 'A collector is already active'}
try {
    $null=$signal.Set()
    $timer=[Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Seconds 2
        if($process.HasExited -or (Get-FileHash $ini).Hash -ne $stamp){throw 'Client or settings changed'}
        if($timer.Elapsed.TotalSeconds -gt 285){throw 'Incomplete profile. Check client compatibility and the validation log.'}
        if(!(Test-Path $log)){continue}
        $stream=[IO.File]::Open($log,'Open','Read','ReadWrite')
        try {
            if($stream.Length -lt $offset -or $stream.Length-$offset -gt 32MB){throw 'Log rotated or capture too large'}
            $stream.Position=$offset
            $reader=[IO.StreamReader]::new($stream)
            try {$rows=@($reader.ReadToEnd() -split '\r?\n' | Where-Object { $_.StartsWith("FENB_POSE,$ClientId,") })}
            finally {$reader.Dispose()}
        } finally {$stream.Dispose()}
    } until($rows.Count -and $rows[-1] -match '^FENB_POSE,\d+,\d+,9,N,')
} finally {
    $null=$signal.Reset()
    $signal.Dispose()
}
$rows | Set-Content -LiteralPath $raw -Encoding Ascii
node (Join-Path $PSScriptRoot 'analyze-pose-profile.mjs') $raw $dest
if($LASTEXITCODE){throw 'Profile failed validation'}
Write-Output "Validated profile in $dest"
