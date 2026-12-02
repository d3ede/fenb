# Embedded in the DLL; only this local script is executed, never downloaded code.
param(
    [ValidateSet('Check','Install','Rollback','Library')][string]$Mode='Library',
    [string]$Root,
    [string]$CurrentVersion,
    [int]$OwnerId,
    [long]$OwnerStart,
    [string]$InstalledMessage,
    [string]$RestoredMessage,
    [string]$FailureMessage,
    [switch]$CheckOnly
)
$ErrorActionPreference='Stop'
if($CheckOnly -and $Mode -notin @('Check','Library')) { throw 'Modloader updates are check-only' }

function Version-Number([string]$Value) {
    if($Value -cnotmatch '^\d\.\d[a-h]$'){throw 'Invalid version'}
    return ([int][char]$Value[0]-48)*80+([int][char]$Value[2]-48)*8+([int][char]$Value[3]-97)
}
function Hash([string]$Path) { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }
function Write-State([string]$State,[string]$Version='') {
    $text=$State+"`n"+$Version+"`n"
    $temp=Join-Path $Work 'state.tmp'
    [IO.File]::WriteAllText($temp,$text,[Text.Encoding]::ASCII)
    $dest=Join-Path $Work 'state.txt'
    if([IO.File]::Exists($dest)){[IO.File]::Replace($temp,$dest,[NullString]::Value)}else{[IO.File]::Move($temp,$dest)}
}
function Fetch([string]$Url,[string]$Destination,[long]$Limit) {
    [Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12
    $clock=[Diagnostics.Stopwatch]::StartNew()
    for($redirect=0;$redirect -le 5;$redirect++) {
        $uri=[Uri]$Url
        if($uri.Scheme -ne 'https' -or $uri.Host -notin @('github.com','release-assets.githubusercontent.com','objects.githubusercontent.com')){throw 'Untrusted download host'}
        $request=[Net.HttpWebRequest]::Create($uri)
        $request.UserAgent='FENB-Updater/1'
        $request.AllowAutoRedirect=$false
        $request.Timeout=10000
        $request.ReadWriteTimeout=10000
        $response=$request.GetResponse()
        try {
            if([int]$response.StatusCode -in @(301,302,303,307,308)) {
                $Url=([Uri]::new($uri,$response.Headers['Location'])).AbsoluteUri
                continue
            }
            if([int]$response.StatusCode -ne 200 -or $response.ContentLength -gt $Limit){throw 'Invalid response'}
            $source=$response.GetResponseStream()
            $output=[IO.File]::Open($Destination,[IO.FileMode]::Create,[IO.FileAccess]::Write,[IO.FileShare]::None)
            try {
                $buffer=New-Object byte[] 65536
                [long]$total=0
                while(($count=$source.Read($buffer,0,$buffer.Length)) -gt 0) {
                    $total+=$count
                    if($total -gt $Limit -or $clock.Elapsed.TotalSeconds -gt 90){throw 'Download limit'}
                    $output.Write($buffer,0,$count)
                }
                $output.Flush($true)
            } finally { $output.Dispose();$source.Dispose() }
            return
        } finally { $response.Dispose() }
    }
    throw 'Too many redirects'
}
function Read-Manifest([string]$Path) {
    $m=Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
    $null=Version-Number $m.version
    if($m.schema -ne 1 -or $m.sha256 -cnotmatch '^[a-f0-9]{64}$' -or
        ($m.bytes -isnot [int] -and $m.bytes -isnot [long]) -or $m.bytes -lt 512 -or $m.bytes -gt 33554432){throw 'Invalid manifest'}
    return $m
}
function Verify-Archive([string]$Path,$Manifest) {
    if((Get-Item -LiteralPath $Path).Length -ne $Manifest.bytes -or (Hash $Path) -ne $Manifest.sha256){throw 'Archive checksum mismatch'}
}
function Test-Dll([string]$Path) {
    $data=[IO.File]::ReadAllBytes($Path)
    if($data.Length -lt 256 -or $data.Length -gt 16777216 -or [BitConverter]::ToUInt16($data,0) -ne 0x5a4d){throw 'Invalid DLL'}
    $pe=[BitConverter]::ToInt32($data,60)
    if($pe -lt 64 -or $pe -gt $data.Length-248 -or [BitConverter]::ToUInt32($data,$pe) -ne 0x4550 -or
        [BitConverter]::ToUInt16($data,$pe+4) -ne 0x14c -or [BitConverter]::ToUInt16($data,$pe+24) -ne 0x10b -or
        -not ([BitConverter]::ToUInt16($data,$pe+22) -band 0x2000)){throw 'Expected x86 DLL'}
}
function Extract-Payload([string]$Archive) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip=[IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        $allowed=@('d3d9.dll','FENB.ini','INSTALL.txt','LICENSES.txt')
        if($zip.Entries.Count -ne 4){throw 'Unexpected archive entries'}
        foreach($name in $allowed) {
            $matches=@($zip.Entries | Where-Object { $_.FullName -ceq $name })
            if($matches.Count -ne 1 -or $matches[0].Length -gt 16777216){throw 'Invalid archive payload'}
            if($name -in @('d3d9.dll','LICENSES.txt')) {
                [IO.Compression.ZipFileExtensions]::ExtractToFile($matches[0],(Join-Path $Work ('new.'+$name)),$true)
            }
        }
    } finally { $zip.Dispose() }
    Test-Dll (Join-Path $Work 'new.d3d9.dll')
}
function Replace-Checked([string]$Source,[string]$Target,[string]$Expected) {
    # Copy first: the rollback snapshot survives a failed or interrupted restoration.
    $temp=$Target+'.fenb-tmp'
    [IO.File]::Copy($Source,$temp,$true)
    if((Hash $temp) -ne $Expected){throw 'Copy verification failed'}
    for($attempt=0;$attempt -lt 40;$attempt++) {
        try {
            if([IO.File]::Exists($Target)){[IO.File]::Replace($temp,$Target,[NullString]::Value)}else{[IO.File]::Move($temp,$Target)}
            if((Hash $Target) -ne $Expected){throw 'Replacement verification failed'}
            return
        } catch {
            if($attempt -eq 39 -or -not [IO.File]::Exists($temp)){throw}
            Start-Sleep -Milliseconds 250
        }
    }
}
function Save-Rollback {
    if(Test-Path -LiteralPath (Join-Path $Work 'transaction.txt')){throw 'Recover the pending transaction first'}
    $target=Join-Path $Root 'd3d9.dll'
    Test-Dll $target
    $dllHash=Hash $target
    $notice=Join-Path $Root 'LICENSES.txt'
    $noticeHash=if([IO.File]::Exists($notice)){Hash $notice}else{''}
    # Verify the complete next snapshot before replacing the single previous generation.
    [IO.File]::Copy($target,(Join-Path $Work 'rollback-next.dll'),$true)
    if((Hash (Join-Path $Work 'rollback-next.dll')) -ne $dllHash){throw 'Backup verification failed'}
    if($noticeHash) {
        [IO.File]::Copy($notice,(Join-Path $Work 'rollback-next.txt'),$true)
        if((Hash (Join-Path $Work 'rollback-next.txt')) -ne $noticeHash){throw 'Notice backup verification failed'}
    }
    Replace-Checked (Join-Path $Work 'rollback-next.dll') (Join-Path $Work 'rollback.dll') $dllHash
    if($noticeHash){Replace-Checked (Join-Path $Work 'rollback-next.txt') (Join-Path $Work 'rollback.LICENSES.txt') $noticeHash}
    elseif(Test-Path -LiteralPath (Join-Path $Work 'rollback.LICENSES.txt')){Remove-Item -LiteralPath (Join-Path $Work 'rollback.LICENSES.txt')}
    [IO.File]::WriteAllText((Join-Path $Work 'rollback.json'),(@{dll=$dllHash;notices=$noticeHash}|ConvertTo-Json))
    foreach($name in @('rollback-next.dll','rollback-next.txt')) {
        $path=Join-Path $Work $name
        if(Test-Path -LiteralPath $path){Remove-Item -LiteralPath $path}
    }
}
function Restore-Rollback {
    $m=Get-Content -LiteralPath (Join-Path $Work 'rollback.json') -Raw | ConvertFrom-Json
    if($m.dll -cnotmatch '^[a-f0-9]{64}$' -or (Hash (Join-Path $Work 'rollback.dll')) -ne $m.dll){throw 'Invalid rollback snapshot'}
    Test-Dll (Join-Path $Work 'rollback.dll')
    if($m.notices -and (Hash (Join-Path $Work 'rollback.LICENSES.txt')) -ne $m.notices){throw 'Invalid rollback notices'}
    Replace-Checked (Join-Path $Work 'rollback.dll') (Join-Path $Root 'd3d9.dll') $m.dll
    if($m.notices){Replace-Checked (Join-Path $Work 'rollback.LICENSES.txt') (Join-Path $Root 'LICENSES.txt') $m.notices}
    Write-State 'Restored'
    $journal=Join-Path $Work 'transaction.txt'
    if(Test-Path -LiteralPath $journal){Remove-Item -LiteralPath $journal}
}
function Install-Payload {
    Save-Rollback
    $journal=Join-Path $Work 'transaction.txt'
    [IO.File]::WriteAllText($journal,'pending')
    try {
        Replace-Checked (Join-Path $Work 'new.d3d9.dll') (Join-Path $Root 'd3d9.dll') (Hash (Join-Path $Work 'new.d3d9.dll'))
        Replace-Checked (Join-Path $Work 'new.LICENSES.txt') (Join-Path $Root 'LICENSES.txt') (Hash (Join-Path $Work 'new.LICENSES.txt'))
    } catch {
        Restore-Rollback
        throw
    }
    Remove-Item -LiteralPath $journal
}
function Wait-Owner {
    # OwnerId=0 is reserved for manual recovery after closing the game.
    if($OwnerId -le 0){return}
    $owner=Get-Process -Id $OwnerId -ErrorAction SilentlyContinue
    if($owner -and $owner.StartTime.ToUniversalTime().ToFileTimeUtc() -eq $OwnerStart){$owner.WaitForExit()}
}
function Notify([string]$Text) {
    Clean-Temporary
    if($lock){$lock.Dispose();$script:lock=$null}
    if($Text) {
        try {
            Add-Type -AssemblyName System.Windows.Forms
            [Windows.Forms.MessageBox]::Show($Text,'FENB') | Out-Null
        } catch { } # Notification failure cannot turn a verified install into failure.
    }
}
function Clean-Temporary {
    if($script:cleaned){return}
    foreach($name in @('download.zip','manifest.tmp','new.d3d9.dll','new.LICENSES.txt',
        'rollback-next.dll','rollback-next.txt','rollback.dll.fenb-tmp','rollback.LICENSES.txt.fenb-tmp')) {
        $path=Join-Path $Work $name
        if(Test-Path -LiteralPath $path){Remove-Item -LiteralPath $path -ErrorAction SilentlyContinue}
    }
    foreach($name in @('d3d9.dll.fenb-tmp','LICENSES.txt.fenb-tmp')) {
        $path=Join-Path $Root $name
        if(Test-Path -LiteralPath $path){Remove-Item -LiteralPath $path -ErrorAction SilentlyContinue}
    }
    $script:cleaned=$true
}
if($Mode -eq 'Library'){return}

# The caller supplies its own DLL directory, not a remotely supplied filesystem path.
$Root=[IO.Path]::GetFullPath($Root)
$Work=Join-Path $Root $(if($CheckOnly){'FENB-mod-update'}else{'FENB-update'})
[IO.Directory]::CreateDirectory($Work) | Out-Null
$lock=$null
try {
    # An exclusive file handle serializes every controller, device and game process.
    $lock=[IO.File]::Open((Join-Path $Work 'lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
} catch { exit 3 }
try {
    if($Mode -eq 'Check') {
        if(-not $CheckOnly -and (Test-Path -LiteralPath (Join-Path $Work 'transaction.txt'))) {
            Write-State 'RollbackReady'
            Wait-Owner
            $gameExited=$true
            Restore-Rollback
            Notify $RestoredMessage
            exit 0
        }
        Write-State 'Checking'
        $path=Join-Path $Work 'manifest.tmp'
        Fetch 'https://github.com/d3ede/fenb/releases/latest/download/FENB-update.json' $path 4096
        $m=Read-Manifest $path
        [IO.File]::Copy($path,(Join-Path $Work 'manifest.json'),$true)
        if((Version-Number $m.version) -gt (Version-Number $CurrentVersion)){Write-State 'Available' $m.version}
        else{Write-State 'Current'}
    } elseif($Mode -eq 'Rollback') {
        # Validate now as well as after exit, before asking the player to close the game.
        $m=Get-Content -LiteralPath (Join-Path $Work 'rollback.json') -Raw | ConvertFrom-Json
        if((Hash (Join-Path $Work 'rollback.dll')) -ne $m.dll){throw 'Invalid rollback snapshot'}
        Test-Dll (Join-Path $Work 'rollback.dll')
        if($m.notices -and (Hash (Join-Path $Work 'rollback.LICENSES.txt')) -ne $m.notices){throw 'Invalid rollback notices'}
        Write-State 'RollbackReady'
        Wait-Owner
        $gameExited=$true
        Restore-Rollback
        Notify $RestoredMessage
    } else {
        Write-State 'Downloading'
        $m=Read-Manifest (Join-Path $Work 'manifest.json')
        if((Version-Number $m.version) -le (Version-Number $CurrentVersion)){throw 'Update is not newer'}
        $archive=Join-Path $Work 'download.zip'
        Fetch ("https://github.com/d3ede/fenb/releases/download/v"+$m.version+"/FENB-"+$m.version+"-win32.zip") $archive $m.bytes
        Verify-Archive $archive $m
        Extract-Payload $archive
        # Prove write access before presenting the restart prompt.
        $probe=Join-Path $Root 'd3d9.dll.fenb-tmp'
        [IO.File]::WriteAllText($probe,'FENB write probe')
        Remove-Item -LiteralPath $probe
        Write-State 'Ready' $m.version
        Wait-Owner
        $gameExited=$true
        Write-State 'Installing' $m.version
        Install-Payload
        Write-State 'Installed' $m.version
        Notify $InstalledMessage
    }
} catch {
    # A failed replacement may already have restored the previous DLL.
    if(-not (Test-Path -LiteralPath (Join-Path $Work 'state.txt')) -or
        (Get-Content -LiteralPath (Join-Path $Work 'state.txt') -First 1) -ne 'Restored'){Write-State 'Failed'}
    [IO.File]::WriteAllText((Join-Path $Work 'error.txt'),$_.Exception.Message)
    if($gameExited){
        if((Get-Content -LiteralPath (Join-Path $Work 'state.txt') -First 1) -eq 'Restored'){Notify $RestoredMessage}
        else{Notify $FailureMessage}
    }
    exit 1
} finally {
    if(-not $CheckOnly){Clean-Temporary}
    if($lock){$lock.Dispose()}
}
