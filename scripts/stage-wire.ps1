# SJ-Multiview 1.2.1 · SunjooAn · OBS 33
param([Parameter(Mandatory)][string]$Destination,
      [string]$Runtime=(Join-Path $PSScriptRoot '../.local/wire-runtime'))
$ErrorActionPreference='Stop'
$src=Join-Path $PSScriptRoot '../wireless'
$rt=(Resolve-Path -LiteralPath $Runtime).Path
if(!(Test-Path "$rt/python.exe")){throw 'Prepare the embedded CPython 3.12 x64 runtime first.'}
$actual=& "$rt/python.exe" -B -c "import av,aiortc,numpy,qrcode,aiohttp,PIL; from importlib.metadata import distributions;print(chr(10).join(sorted(d.name+'=='+d.version for d in distributions())))"
if($LASTEXITCODE -or (Compare-Object (Get-Content "$src/requirements.txt") $actual)){throw 'wire runtime mismatch'}
if(Test-Path $Destination){throw "Use an empty stage: $Destination"}
New-Item $Destination -ItemType Directory -Force | Out-Null
foreach($item in Get-ChildItem $rt -File -Recurse){
    $rel=[IO.Path]::GetRelativePath($rt,$item.FullName).Replace('\','/')
    if($rel -match '(__pycache__|\.pyc$|^Lib/site-packages/bin/|^Lib/site-packages/numpy/.*/tests/|^Lib/site-packages/numpy/tests/)'){continue}
    if($rel -notlike 'Lib/*' -and $rel -notmatch '^(python\.exe|python312\._pth|python312\.zip|LICENSE\.txt|[a-zA-Z_0-9-]+\.(pyd|dll))$'){continue}
    $path=Join-Path $Destination $rel
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
    Copy-Item -LiteralPath $item.FullName -Destination $path
}
Copy-Item "$src/service.py","$src/viewer.html","$src/requirements.txt" $Destination
& "$Destination/python.exe" -B -c 'import service'
if($LASTEXITCODE){throw 'wire import failed'}


