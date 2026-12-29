# Invoked after the full build and both offscreen checks. Never zip the build tree.
param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference='Stop'
$root=Join-Path $PSScriptRoot '.build'
$asset=Join-Path $root "road_trip_shift_$($Version)_win64.zip"
$plugin=Join-Path $root 'host/plugins/road_trip_shift.dll'
$hostDll=Join-Path $root 'host/dxgi.dll'
if((Get-Item $plugin).VersionInfo.ProductVersion -ne $Version -or
   (Get-FileHash $plugin).Hash -ne (Get-FileHash "$root/core/plugins/road_trip_shift.dll").Hash){
    throw 'The core and graphics tests must use the same release DLL.'
}
$docs=@(
    "ROAD TRIP SHIFT  $Version   |   ATS   |   Windows x64"
    Get-Content "$PSScriptRoot/INSTALL.txt" -Raw
    "SHA-256"
    "$((Get-FileHash $plugin).Hash)  road_trip_shift.dll"
    "$((Get-FileHash $hostDll).Hash)  dxgi.dll"
    ''
    'Third-party notices'
    'ReShade 6.9.1 Full Add-On x64 (dxgi.dll) and ReShade API headers'
    'https://github.com/crosire/reshade/tree/v6.9.1'
    Get-Content "$PSScriptRoot/viper_t56_dx11/sdk/reshade/LICENSE.md" -Raw
    foreach($notice in Get-ChildItem "$PSScriptRoot/third_party/licenses/*.txt" | Sort-Object Name){
        $notice.Name
        Get-Content -LiteralPath $notice.FullName -Raw
    }
) -join [Environment]::NewLine
$docs | Set-Content "$root/README.txt" -Encoding utf8BOM
$files=[ordered]@{
    'bin/win_x64/plugins/road_trip_shift.dll'=$plugin
    'bin/win_x64/dxgi.dll'=$hostDll
    'README.txt'="$root/README.txt"
}
$stream=[IO.File]::Open($asset,[IO.FileMode]::Create)
try {
    $zip=[IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Create)
    try{
        foreach($file in $files.GetEnumerator()){
            $entry=$zip.CreateEntry($file.Key)
            $entry.LastWriteTime=[DateTimeOffset]::new(2000,1,1,0,0,0,[TimeSpan]::Zero)
            $inputFile=[IO.File]::OpenRead($file.Value)
            try{
                $outputFile=$entry.Open()
                try { $inputFile.CopyTo($outputFile) } finally { $outputFile.Dispose() }
            } finally { $inputFile.Dispose() }
        }
    } finally { $zip.Dispose() }
} finally { $stream.Dispose() }
$zip=[IO.Compression.ZipFile]::OpenRead($asset)
try {
    if($zip.Entries.Count -ne $files.Count){throw 'Unexpected file count'}
    foreach($file in $files.GetEnumerator()){
        $s=$zip.GetEntry($file.Key).Open()
        try {
            if((Get-FileHash -InputStream $s).Hash -ne (Get-FileHash $file.Value).Hash){throw "Mismatch: $($file.Key)"}
        } finally { $s.Dispose() }
    }
} finally { $zip.Dispose() }
Write-Host "Verified $asset"
Write-Host "SHA-256 $((Get-FileHash $asset).Hash)"
