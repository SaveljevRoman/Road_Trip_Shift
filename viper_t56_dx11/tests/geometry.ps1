# Read-only model compatibility check. No SCS files are exported.
param([string]$Archive = (Join-Path $PSScriptRoot '..\..\dlc_rt_dodge.scs'), [switch]$VerifyDx11, [switch]$RealHost)
$ErrorActionPreference='Stop'
function Read-T56Chunk([long]$Offset,[int]$Count,[bool]$Compressed) {
    $inFile.BaseStream.Position=$Offset
    $data=$inFile.ReadBytes($Count)
    if (!$Compressed) { return ,$data }
    $stream=[IO.Compression.ZLibStream]::new([IO.MemoryStream]::new($data),[IO.Compression.CompressionMode]::Decompress)
    $out=[IO.MemoryStream]::new()
    try { $stream.CopyTo($out); return ,$out.ToArray() } finally { $stream.Dispose(); $out.Dispose() }
}
$inFile=[IO.BinaryReader]::new([IO.File]::OpenRead((Resolve-Path -LiteralPath $Archive)))
try {
    if ($inFile.ReadUInt32() -ne 0x23534353 -or $inFile.ReadUInt16() -ne 2) { throw 'Expected SCS HashFS v2' }
    $inFile.BaseStream.Position=12
    $total=$inFile.ReadUInt32()
    $isize=$inFile.ReadUInt32()
    $words=$inFile.ReadUInt32()
    $msize=$inFile.ReadUInt32()
    $ip=$inFile.ReadUInt64()
    $mp=$inFile.ReadUInt64()
    if ($total -gt 100000 -or $words -gt 4000000) {throw 'Unexpected DLC index'}
    $idx=Read-T56Chunk $ip $isize $true
    $meta=Read-T56Chunk $mp $msize $true
    # HashFS path key of vehicle/car/dodge_vipergts_02/interior/coupe_int.pmg
    for ($i=0; $i -lt $total; $i++) {
        $p=16*$i
        if ([BitConverter]::ToUInt64($idx,$p).ToString('x16') -ne 'da905022e218fad9') {continue}
        $m=4*[BitConverter]::ToUInt32($idx,$p+8)
        if ($meta[$m+3] -ne 128) {throw 'Unexpected entry type'}
        $o=4*([BitConverter]::ToUInt32($meta,$m) -band 0xffffff)
        $len=[BitConverter]::ToUInt32($meta,$o) -band 0xffffff
        $pos=16L*[BitConverter]::ToUInt32($meta,$o+12)
        $codec=$meta[$o+3] -shr 4
        if ($codec -gt 1) {throw 'Unexpected compression'}
        $model=Read-T56Chunk $pos $len ($codec -eq 1)
        break
    }
} finally { $inFile.Dispose() }
function Get-T56Field([int]$at) { [BitConverter]::ToInt32($model,$at) }
if (!$model -or $model.Length -ne 3754108 -or (Get-T56Field 0) -ne 0x506d6715 -or (Get-T56Field 4) -ne 49) {
    throw 'The local Viper model differs from the supported version.'
}
$pieces=Get-T56Field 84
$results=foreach($n in 5,11,18,19,34) {
    $p=$pieces+100*$n
    $vb=Get-T56Field ($p+64)
    $ib=Get-T56Field ($p+96)
    $nv=Get-T56Field ($p+4)
    $ni=Get-T56Field $p
    $stride=((Get-T56Field ($p+164))-$vb)/$nv
    $used=[Collections.Generic.HashSet[int]]::new()
    for($i=0;$i -lt $ni;$i++) { [void]$used.Add([BitConverter]::ToUInt16($model,$ib+2*$i)) }
    if ($stride -ne 52 -or $used.Count -ne $nv -or ($used | Measure-Object -Maximum).Maximum -ne ($nv-1)) {throw "Unexpected geometry for $n"}
    $range=0..5 | ForEach-Object {[Math]::Round([BitConverter]::ToSingle($model,$p+36+4*$_),6)}
    [pscustomobject]@{Piece=$n;Vertices=$nv;Indices=$ni;Stride=$stride;Bounds=($range -join ',');VB=$vb;IB=$ib}
}
$results | Format-Table -AutoSize | Out-String -Width 180 | Write-Host
if ($VerifyDx11) {
    # Feed the five input ranges directly to the local numeric test. No files are extracted.
    $relative=if ($RealHost) {'..\build\host\check.exe'} else {'..\build\check.exe'}
    $app=[Diagnostics.ProcessStartInfo]::new((Resolve-Path -LiteralPath (Join-Path $PSScriptRoot $relative)).Path)
    $app.WorkingDirectory=[IO.Path]::GetDirectoryName($app.FileName)
    $app.UseShellExecute=$false
    $app.CreateNoWindow=$true
    $app.RedirectStandardInput=$true
    $test=[Diagnostics.Process]::Start($app)
    try {
        try {
            foreach ($r in $results) {
                $test.StandardInput.BaseStream.Write($model,$r.VB,52*$r.Vertices)
                $test.StandardInput.BaseStream.Write($model,$r.IB,2*$r.Indices)
            }
        } finally { $test.StandardInput.Close() }
        $test.WaitForExit()
        if ($test.ExitCode -ne 0) {throw "DX11 check failed ($($test.ExitCode))"}
    } finally { $test.Dispose() }
}
