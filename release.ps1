# Build and check a local release archive. This does not publish or install it.
param()
$ErrorActionPreference='Stop'
Set-Location -LiteralPath $PSScriptRoot

$versionSource=Get-Content -LiteralPath 'src/version.hpp' -Raw
$versionMatch=[regex]::Match($versionSource,'FENBVersion\[\]\s*=\s*"(\d\.\d[a-h])"')
if(-not $versionMatch.Success){throw 'Invalid public version in src/version.hpp'}
$version=$versionMatch.Groups[1].Value

$staging=Join-Path $PSScriptRoot ('build/release-'+[guid]::NewGuid().ToString('N'))
& './build.ps1' -Tests -OutputDirectory $staging
node tools/verify-binary.mjs (Join-Path $staging 'FENB.dll')
if($LASTEXITCODE){throw 'Release binary verification failed'}
if((Get-Content -LiteralPath 'src/version.hpp' -Raw) -cne $versionSource){
    throw 'Version or update counter changed during the build; run release.ps1 again'
}

# Native fixtures may save settings beside their DLL. Always ship pristine defaults.
Copy-Item -LiteralPath 'config/FENB.ini' -Destination (Join-Path $staging 'FENB.ini') -Force
node tools/prepare-distribution.mjs $staging
if($LASTEXITCODE){throw 'Release documentation generation failed'}

# Never archive dist wholesale: it can contain logs, tests and personal profiles.
New-Item -ItemType Directory -Force -Path (Join-Path $staging 'mods') | Out-Null
Copy-Item -LiteralPath (Join-Path $staging 'FENB.dll') -Destination (Join-Path $staging 'mods/FENB.dll')
$files=@('mods/FENB.dll','FENB.ini','INSTALL.txt','LICENSES.txt')
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$temporary=Join-Path $staging 'release.zip'
$destination=Join-Path $PSScriptRoot "dist/FENB-$version-win32.zip"
try{
    $archive=[System.IO.Compression.ZipFile]::Open($temporary,[System.IO.Compression.ZipArchiveMode]::Create)
    try{
        foreach($file in $files){
            $source=Join-Path $staging $file
            [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive,$source,$file,[System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
        }
    }finally{$archive.Dispose()}

    # Read back every payload before replacing an existing local archive.
    $archive=[System.IO.Compression.ZipFile]::OpenRead($temporary)
    try{
        if($archive.Entries.Count -ne $files.Count){throw 'Unexpected release archive contents'}
        foreach($file in $files){
            $entry=$archive.GetEntry($file)
            if(-not $entry){throw "Missing release entry: $file"}
            $stream=$entry.Open()
            $sha=[System.Security.Cryptography.SHA256]::Create()
            try{$actual=[BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','')}
            finally{$sha.Dispose();$stream.Dispose()}
            $expected=(Get-FileHash -LiteralPath (Join-Path $staging $file) -Algorithm SHA256).Hash
            if($actual -ne $expected){throw "Release entry verification failed: $file"}
        }
    }finally{$archive.Dispose()}
    New-Item -ItemType Directory -Force -Path (Join-Path $PSScriptRoot 'dist') | Out-Null
    Move-Item -LiteralPath $temporary -Destination $destination -Force
}finally{
    if(Test-Path -LiteralPath $temporary){Remove-Item -LiteralPath $temporary}
}
node tools/prepare-update.mjs (Join-Path $staging 'mods/FENB.dll') dist
if($LASTEXITCODE){throw 'Update manifest generation failed'}
Get-Item -LiteralPath $destination,"dist/FENB-$version-win32.dll",'dist/FENB-mod-update.ini' | Select-Object FullName,Length
