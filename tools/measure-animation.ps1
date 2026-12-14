# Windows PowerShell or pwsh. Reads a running client's events only.
# Use the regular DLL, never the diagnostics build. Switch only when prompted.
param([int]$ClientId=0,[ValidateRange(1,60)][int]$Seconds=60,
    [ValidatePattern('^[AB]+$')][string]$Sequence='ABBAABBAABBA',
    [string]$ReferenceDll=(Join-Path $PSScriptRoot '..\dist\FENB.dll'),
    [string]$OutputDirectory=(Join-Path $PSScriptRoot '..\artifacts'))
$ErrorActionPreference='Stop'
function Measure-FenbIntervals([string]$XmlPath,[int]$Client,[string]$Csv,[switch]$Preview) {
    $culture=[Globalization.CultureInfo]::InvariantCulture
    # tracerpt can round the UTC offset differently within one trace. Compare
    # raw performance counter ticks using the frequency recorded in the header.
    $frequency=0L
    $lost=$null
    $buffersLost=$null
    $starts=@{}
    $intervals=[Collections.Generic.List[object]]::new()
    $previous=$null
    $begin=$null
    $thread=$null
    $reader=[Xml.XmlReader]::Create($XmlPath)
    try {
        while($reader.ReadToFollowing('Event','http://schemas.microsoft.com/win/2004/08/events/event')) {
            $fragment=$reader.ReadSubtree()
            $eventDoc=[xml]::new()
            try { $eventDoc.Load($fragment) } finally { $fragment.Close() }
            $s=$eventDoc.Event.System
            if($s.Provider.Guid -eq '{9e814aad-3204-11d2-9a82-006008a86939}' -and !$frequency){
                foreach($field in $eventDoc.Event.EventData.Data){
                    if($field.Name -eq 'PerfFreq'){$frequency=[long]$field.InnerText}
                    if($field.Name -eq 'EventsLost'){$lost=[long]$field.InnerText}
                    if($field.Name -eq 'BuffersLost'){$buffersLost=[long]$field.InnerText}
                }
                if($lost -ne 0 -or $buffersLost -ne 0){throw 'ETW loss check failed'}
            }
            if($s.Provider.Name -ne 'Microsoft-Windows-D3D9' -or [int]$s.Execution.ProcessID -ne $Client){continue}
            if($s.Task -eq '2' -and !$Preview){throw 'Device reset during capture'}
            if($s.Task -ne '1'){continue}
            $tid=[int]$s.Execution.ThreadID
            if($frequency -le 0 -or !$s.TimeCreated.RawTime){throw 'Missing QPC frequency or timestamp'}
            $time=[long]$s.TimeCreated.RawTime
            if($s.Opcode -eq '1'){
                if($starts.ContainsKey($tid)){throw 'Missing Present stop'}
                $starts[$tid]=$time
                continue
            }
            if($s.Opcode -ne '2' -or !$starts.ContainsKey($tid)){continue}
            if($null -eq $thread){$thread=$tid}
            if($tid -ne $thread){throw 'Multiple Present threads'}
            $start=$starts[$tid]
            $starts.Remove($tid)
            if($time -lt $start){throw 'Negative Present duration'}
            if($null -eq $begin){$begin=$start}
            if($null -ne $previous){
                if($start -le $previous){throw 'Unordered events'}
                $intervals.Add([pscustomobject]@{
                    elapsed_ms=(1000.0*($start-$begin)/$frequency).ToString('F4',$culture)
                    interval_ms=(1000.0*($start-$previous)/$frequency).ToString('F4',$culture)
                    present_ms=(1000.0*($time-$start)/$frequency).ToString('F4',$culture)
                })
            }
            $previous=$start
        }
    } finally { $reader.Close() }
    if(!$intervals.Count){throw 'No complete D3D9 Present intervals'}
    $intervals | Export-Csv -LiteralPath $Csv -NoTypeInformation -Encoding UTF8
    $x=@($intervals | ForEach-Object {[double]::Parse($_.interval_ms,$culture)} | Sort-Object)
    $n=$x.Count
    [pscustomobject]@{
        count=$n
        seconds=($previous-$begin)/$frequency
        fps=$frequency*$n/($previous-$begin)
        mean_ms=1000.0*($previous-$begin)/$frequency/$n
        low1=1000.0/($x | Select-Object -Last ([int][math]::Ceiling(.01*$n)) | Measure-Object -Average).Average
        low01=1000.0/($x | Select-Object -Last ([int][math]::Ceiling(.001*$n)) | Measure-Object -Average).Average
        p95_ms=$x[[math]::Ceiling($n*.95)-1]
        p99_ms=$x[[math]::Ceiling($n*.99)-1]
        tid=$thread
    }
}
function Get-FenbState([string]$Ini) {
    $v=Get-Content -LiteralPath $Ini | Where-Object {$_ -match '^multithreaded_animation=([01])$'} | Select-Object -First 1
    if($v -eq 'multithreaded_animation=1'){return 'B'}
    if($v -eq 'multithreaded_animation=0'){return 'A'}
    throw 'Open the panel and save the current settings first.'
}
$clients=@(Get-Process -Name Neuz | Where-Object {!$ClientId -or $_.Id -eq $ClientId})
if($clients.Count -ne 1){throw 'Specify a single running client via -ClientId'}
$client=$clients[0]
# Sample only the foreground window handle. Never activate or send input to it.
if(-not ('FenbCaptureFocus' -as [type])){
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class FenbCaptureFocus {
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
}
'@
}
$window=$client.MainWindowHandle
if($window -eq [IntPtr]::Zero){throw 'No visible client window'}
$root=Split-Path $client.Path
$ini=Join-Path $root 'FENB.ini'
$dll=Join-Path $root 'mods\FENB.dll'
if((Get-FileHash -LiteralPath $dll).Hash -ne (Get-FileHash -LiteralPath $ReferenceDll).Hash){throw 'Expected the normal FENB 2.1g build'}
if(!($client.Modules | Where-Object {$_.FileName -eq $dll})){throw 'FENB is not loaded in this process'}
if((Get-Item -LiteralPath $dll).LastWriteTime -gt $client.StartTime){throw 'Restart the game with the new DLL first'}
$folder=Join-Path $OutputDirectory ('live-'+(Get-Date -Format yyyyMMdd-HHmmss))
New-Item -ItemType Directory -Path $folder | Out-Null
$initial=(Get-Content -LiteralPath $ini | Where-Object {$_ -notmatch '^(multithreaded_animation|panel_page|open_on_start)='}) -join [Environment]::NewLine
$index=0
foreach($mode in $Sequence.ToUpperInvariant().ToCharArray()){
    ++$index
    $desired=if($mode -ceq 'A'){'OFF'}else{'ON'}
    Write-Host "Step $index/$($Sequence.Length). Set Multithreading $desired, close panel, keep camera still. Waiting for saved setting."
    $deadline=[datetime]::UtcNow.AddMinutes(5)
    while((Get-FenbState $ini) -ne [string]$mode){
        if($client.HasExited){throw 'Client closed'}
        if([datetime]::UtcNow -gt $deadline){throw 'Timed out waiting for toggle'}
        Start-Sleep -Milliseconds 500
    }
    Start-Sleep -Seconds 15
    $stamp=(Get-FileHash -LiteralPath $ini).Hash
    if((Get-FenbState $ini) -ne [string]$mode -or $initial -ne ((Get-Content -LiteralPath $ini | Where-Object {$_ -notmatch '^(multithreaded_animation|panel_page|open_on_start)='}) -join [Environment]::NewLine)){throw 'Other settings changed'}
    $temp=Join-Path $folder ([guid]::NewGuid().ToString('N'))
    $session="FENB21g_$PID"
    & logman start $session -ct perf -p Microsoft-Windows-D3D9 0xffffffffffffffff 5 -bs 64 -nb 16 80 -max 128 -f bincirc -o "$temp.etl" -ets | Out-Null
    if($LASTEXITCODE){throw 'Cannot start ETW. Check Windows tracing permissions.'}
    try {
        try {
            $cpu=@{}
            $client.Refresh()
            $started=[datetime]::UtcNow
            foreach($th in $client.Threads){try{$cpu[$th.Id]=$th.TotalProcessorTime.TotalMilliseconds}catch{}}
            $timer=[Diagnostics.Stopwatch]::StartNew()
            $samples=0
            $unfocused=0
            do {
                if([FenbCaptureFocus]::GetForegroundWindow() -ne $window){++$unfocused}
                ++$samples
                Start-Sleep -Milliseconds 100
            } while($timer.Elapsed.TotalSeconds -lt $Seconds)
            $client.Refresh()
            $timer.Stop()
            $usage=@{}
            foreach($th in $client.Threads){if($cpu.ContainsKey($th.Id)){try{$usage[$th.Id]=100*($th.TotalProcessorTime.TotalMilliseconds-$cpu[$th.Id])/$timer.Elapsed.TotalMilliseconds}catch{}}}
        } finally { & logman stop $session -ets | Out-Null }
        if($client.HasExited -or (Get-FileHash -LiteralPath $ini).Hash -ne $stamp){throw 'Client or settings changed during capture'}
        & tracerpt "$temp.etl" -rts -of XML -o "$temp.xml" -y | Out-Null
        if($LASTEXITCODE){throw 'Cannot decode ETW'}
        $data=Measure-FenbIntervals "$temp.xml" $client.Id (Join-Path $folder "$index-$mode.csv")
        if($data.seconds -lt $Seconds*.95){throw 'Incomplete trace'}
        $data | Add-Member -NotePropertyName mode -NotePropertyValue ([string]$mode)
        $data | Add-Member -NotePropertyName main_cpu_percent -NotePropertyValue $usage[$data.tid]
        $data | Add-Member -NotePropertyName focus_samples -NotePropertyValue $samples
        $data | Add-Member -NotePropertyName unfocused -NotePropertyValue $unfocused
        $data | Export-Csv -LiteralPath (Join-Path $folder 'runs.csv') -NoTypeInformation -Encoding UTF8 -Append
        $usage.GetEnumerator() | ForEach-Object {
            [pscustomobject]@{utc=$started.ToString('o'); tid=$_.Key; cpu_percent=$_.Value; present_thread=($_.Key -eq $data.tid)}
        } | Export-Csv -LiteralPath (Join-Path $folder "$index-$mode-threads.csv") -NoTypeInformation -Encoding UTF8
        Write-Host "Completed $index/$($Sequence.Length). FPS $($data.fps)"
        if($unfocused){Write-Warning "Discard this run: client was in the background for $unfocused of $samples samples."}
    } finally {
        foreach($file in "$temp.etl","$temp.xml"){
            if(Test-Path -LiteralPath $file -PathType Leaf){Remove-Item -LiteralPath $file}
        }
    }
}
Write-Host "Completed. Raw intervals and summary in $folder"
