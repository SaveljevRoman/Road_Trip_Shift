# Windows x64, PowerShell 7. Uses only local inputs. Never starts ATS.
param(
    [Parameter(Mandatory)][string]$Compiler,
    [Parameter(Mandatory)][string]$GameExe,
    [string]$DodgeDlc,
    [string]$ReShade,
    [switch]$Package
)
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$Compiler=(Resolve-Path -LiteralPath $Compiler).Path
$GameExe=(Resolve-Path -LiteralPath $GameExe).Path
if($DodgeDlc){$DodgeDlc=(Resolve-Path -LiteralPath $DodgeDlc).Path}
if($Package -and (!$ReShade -or !$DodgeDlc)){throw 'Package requires both -DodgeDlc and -ReShade'}
if($ReShade){
    $ReShade=(Resolve-Path -LiteralPath $ReShade).Path
    if(!$DodgeDlc -or (Get-FileHash -LiteralPath $ReShade).Hash -ne 'DF86E94E6ED75C8CC19866A33064CA6467E6122F8BCDB595F8D234241540852B'){
        throw 'Full check requires the local Dodge DLC and official ReShade 6.9.1 Full Add-On x64.'
    }
}
$originalPath=$env:PATH
Push-Location -LiteralPath $root
try {
    $env:PATH="$(Split-Path -Parent $Compiler);$originalPath"
    $version=[regex]::Match((Get-Content 'src/road_trip_shift.cpp' -Raw),'VERSION="([\d.]+) experimental"').Groups[1].Value
    if(!$version){throw 'Missing version'}
    $flags=@('-std=c++20','-Wall','-Wextra','-Werror','-O2','-static','-s',
        '-Isrc','-Iviper_t56_dx11/sdk/scs/include',"-ffile-prefix-map=$root=.",'-Wl,--no-insert-timestamp')
    $core=@('-fno-exceptions','-fno-rtti')
    $gfx=@('-DNOMINMAX','-DWIN32_LEAN_AND_MEAN','-isystem','viper_t56_dx11/sdk/reshade','-Iviper_t56_dx11/src')
    $libs=@('-luser32','-lshell32','-lole32')
    $objects=@('.build/dx11.o','.build/addon.o')
    function Invoke-RtsCompiler {
        & $Compiler @flags @args
        if($LASTEXITCODE){throw "Compiler failed: $args"}
    }
    [void][IO.Directory]::CreateDirectory("$root/.build/core/plugins")
    Invoke-RtsCompiler @gfx -c viper_t56_dx11/src/dx11.cpp -o .build/dx11.o
    Invoke-RtsCompiler @gfx -c viper_t56_dx11/src/addon.cpp -o .build/addon.o
    $dll='.build/core/plugins/road_trip_shift.dll'
    $windres=Join-Path (Split-Path -Parent $Compiler) 'windres.exe'
    (Get-Content src/version.rc -Raw).Replace('RTS_VERSION',$version.Replace('.',',')+',0').Replace('RTS_TEXT','"'+$version+'"') |
        Set-Content .build/version.rc -Encoding ascii
    & $windres '--preprocessor=gcc -E -xc -DRC_INVOKED' .build/version.rc -O coff -o .build/version.o
    if($LASTEXITCODE){throw 'Version resource failed'}
    Invoke-RtsCompiler @core -shared src/road_trip_shift.cpp @objects .build/version.o -o $dll @libs
    if((Get-Item $dll).VersionInfo.ProductVersion -ne $version){throw 'DLL version mismatch'}
    Invoke-RtsCompiler @core -municode tests/check.cpp @objects -o .build/test.exe @libs
    & ./.build/test.exe $GameExe
    if($LASTEXITCODE){throw 'Road Trip Shift tests failed'}
    if($DodgeDlc){
        Invoke-RtsCompiler @gfx viper_t56_dx11/tests/check.cpp .build/dx11.o -o .build/core/check.exe -ld3d11 -ld3dcompiler_47
        & ./viper_t56_dx11/tests/geometry.ps1 -Archive $DodgeDlc -TestExe .build/core/check.exe
    }
    if($ReShade){
        [void][IO.Directory]::CreateDirectory("$root/.build/host/plugins")
        Copy-Item -LiteralPath $dll -Destination .build/host/plugins/
        Copy-Item -LiteralPath $ReShade -Destination .build/host/dxgi.dll
        Invoke-RtsCompiler @gfx -DT56_REAL_HOST viper_t56_dx11/tests/check.cpp -o .build/host/check.exe -ldxgi -ld3d11 -ld3dcompiler_47
        & ./viper_t56_dx11/tests/geometry.ps1 -Archive $DodgeDlc -TestExe .build/host/check.exe
    }
    if($Package){
        & ./package.ps1 -Version $version
    }
} finally {
    $env:PATH=$originalPath
    Pop-Location
}
