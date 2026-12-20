param([Parameter(Mandatory)][string]$Compiler,[Parameter(Mandatory)][string]$GameExe)
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$build=Join-Path $root '.build'
$pkg=Join-Path $build 'package'
$dest=Join-Path $pkg 'bin/win_x64/plugins'
New-Item -ItemType Directory -Force -Path "$dest/road_trip_shift" |Out-Null
$info=Get-Content "$root/src/road_trip_shift.cpp" -Raw
$version=[regex]::Match($info,'VERSION="([\d.]+) experimental"').Groups[1].Value
if(!$version){throw 'Missing version'}
$flags=@('-std=c++17','-Wall','-Wextra','-Werror','-O2','-static','-fno-exceptions','-fno-rtti','-s',
    "-I$root/src","-I$root/third_party/scs_sdk/include","-ffile-prefix-map=$root=.",'-Wl,--no-insert-timestamp')
$libs=@('-luser32','-lshell32','-lole32')
& $Compiler @flags -municode "$root/tests/check.cpp" -o "$build/test.exe" @libs
if($LASTEXITCODE){throw 'Test build failed'}
& "$build/test.exe" $GameExe
if($LASTEXITCODE){throw 'Tests failed'}
$dll=Join-Path $dest 'road_trip_shift.dll'
& $Compiler @flags -shared "$root/src/road_trip_shift.cpp" -o $dll @libs
if($LASTEXITCODE){throw 'DLL build failed'}
Copy-Item -LiteralPath "$root/road_trip_shift.ini" -Destination "$dest/road_trip_shift/" -Force
Copy-Item -LiteralPath "$root/README.md" -Destination $pkg -Force
New-Item -ItemType Directory -Path "$pkg/licenses" -Force|Out-Null
Copy-Item "$root/third_party/licenses/*" -Destination "$pkg/licenses" -Force
@{version=$version;image_sha256=(Get-FileHash $GameExe).Hash;dll_sha256=(Get-FileHash $dll).Hash;
    verification='Offline tests and signature checks only'} | ConvertTo-Json |Set-Content "$pkg/BUILD-INFO.json"
Compress-Archive -Path "$pkg/*" -DestinationPath "$build/road_trip_shift_${version}_win64.zip" -Force
Get-Content "$pkg/BUILD-INFO.json"
