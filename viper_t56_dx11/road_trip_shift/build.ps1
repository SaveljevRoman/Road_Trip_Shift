# Only compile the local copy. No installation, app launch or game process access.
param([Parameter(Mandatory)][string]$Compiler)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$src=Join-Path $PSScriptRoot 'upstream\src'
$scs=Join-Path $root 'sdk\scs\include'
$out=Join-Path $root 'build\rts'
$base=Join-Path $out 'original'
[void][IO.Directory]::CreateDirectory($base)
$flags=@('-std=c++17','-Wall','-Wextra','-Werror','-O2','-static','-fno-exceptions','-fno-rtti','-s',
    "-I$src","-I$scs","-I$PSScriptRoot","-ffile-prefix-map=$root=.",'-Wl,--no-insert-timestamp',
    '-Wl,--image-base,0x3bea40000')
function Build-T56RoadTrip([string]$Source,[string]$Folder) {
    & $Compiler @flags -shared $Source -o "$Folder\road_trip_shift.dll" -luser32 -lshell32 -lole32
    if ($LASTEXITCODE) {throw 'Road Trip Shift compilation failed'}
}
$file=Join-Path $src 'road_trip_shift.cpp'
Build-T56RoadTrip $file $base
$expected='F93D5FD7C9C18473B2B9B2CE24103AF8A9241860A7DC8B2D0F2D22E17FBA17EB'
if ((Get-FileHash -LiteralPath "$base\road_trip_shift.dll").Hash -ne $expected) {
    throw 'Baseline does not match the installed 0.5.2 release'
}
Write-Host 'Original Road Trip Shift 0.5.2 reproduced byte for byte'
$source=Get-Content -Raw -LiteralPath $file
$additions=[ordered]@{
    '#include "ats/hooks.h"'='#include "visual.hpp"'
    'static void reset_controls(bool keep_lever=false) {'='    rts_visual::clear();'
    '    if(!eligible)controls.release={};'='    rts_visual::publish(now, eligible && lever.engaged, engine_gear, lever.gear);'
}
foreach ($anchor in $additions.Keys) {
    if ([regex]::Matches($source,[regex]::Escape($anchor)).Count -ne 1) {throw "Missing or ambiguous source location $anchor"}
    $source=$source.Replace($anchor,($anchor+[Environment]::NewLine+$additions[$anchor]))
}
$adapted=Join-Path $out 'road_trip_shift.cpp'
[IO.File]::WriteAllText($adapted,$source,[Text.UTF8Encoding]::new($false))
Build-T56RoadTrip $adapted $out
