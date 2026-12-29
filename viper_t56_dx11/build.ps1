# PowerShell 7 on Windows x64. Does not install anything in ATS or launch the game.
param(
    [string]$Toolchain=(Join-Path $PSScriptRoot '..\codex_eco_cruise\research\toolchain\w64devkit\bin'),
    [switch]$VerifyDx11,
    [switch]$RealHost
)
$ErrorActionPreference='Stop'
$originalPath=$env:PATH
Push-Location -LiteralPath $PSScriptRoot
try {
    $bin=(Resolve-Path -LiteralPath $Toolchain).Path
    $env:PATH="$bin;$originalPath"
    $flags=@('-std=c++20','-O2','-Wall','-Wextra','-DNOMINMAX','-DWIN32_LEAN_AND_MEAN',
             '-isystem','sdk/reshade','-isystem','sdk/scs/include','-Isrc','-static','-s',
             '-Wl,--no-insert-timestamp')
    function Invoke-T56Compiler([string[]]$Arguments){
        & "$bin\g++.exe" @flags @Arguments
        if($LASTEXITCODE -ne 0){throw "Compiler exit $LASTEXITCODE"}
    }
    [void][IO.Directory]::CreateDirectory((Join-Path $PSScriptRoot 'build'))
    & .\road_trip_shift\build.ps1 -Compiler "$bin\g++.exe"
    Invoke-T56Compiler @('-shared','src/telemetry.cpp','-o','build/viper_t56_reader.dll')
    Invoke-T56Compiler @('-c','src/dx11.cpp','-o','build/dx11.o')
    Invoke-T56Compiler @('-shared','src/addon.cpp','build/dx11.o','-o','build/viper_t56.addon64')
    if($VerifyDx11){
        Invoke-T56Compiler @('tests/check.cpp','build/dx11.o','-o','build/check.exe','-ld3d11','-ld3dcompiler_47')
        & .\tests\geometry.ps1 -VerifyDx11
    }
    if($RealHost){
        if((Get-FileHash -LiteralPath 'package\dxgi.dll' -Algorithm SHA256).Hash -ne 'DF86E94E6ED75C8CC19866A33064CA6467E6122F8BCDB595F8D234241540852B'){
            throw 'Unexpected ReShade version. Test expects official 6.9.1 Full Add-on x64.'
        }
        [void][IO.Directory]::CreateDirectory((Join-Path $PSScriptRoot 'build\host'))
        Copy-Item -LiteralPath 'package\dxgi.dll','build\viper_t56.addon64','build\viper_t56_reader.dll' -Destination 'build\host'
        Invoke-T56Compiler @('-shared','tests/bridge.cpp','-o','build/host/road_trip_shift.dll')
        Invoke-T56Compiler @('-DT56_REAL_HOST','tests/check.cpp','-o','build/host/check.exe','-ldxgi','-ld3d11','-ld3dcompiler_47')
        & .\tests\geometry.ps1 -VerifyDx11 -RealHost
    }
} finally {
    $env:PATH=$originalPath
    Pop-Location
}
