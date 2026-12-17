# Run in a Visual Studio x64 developer shell with Windows SDK 26100.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
function check { if ($LASTEXITCODE -ne 0) { throw "Build command failed: $LASTEXITCODE" } }
function fetchFile($name,$digest) {
  $url = "https://github.com/obsproject/obs-studio/releases/download/33.0.3/OBS-Studio-33.0.3-$name"
  curl.exe -fLsS --retry 3 -o $name $url
  check
  if ((Get-FileHash $name -Algorithm SHA256).Hash -ne $digest) { throw "Invalid hash: $name" }
}
fetchFile 'Sources.tar.gz' '784879e4ce0c5cc69a34bb6ae0ed7f0a7c5fad59950ba04c3b43614f1df41a0c'
fetchFile 'Windows-x64.zip' '18a68c325adbda6f6082d5281021a8d1e35a6432842800618e8690b71925c107'
New-Item -ItemType Directory -Force -Path sdk,obs,package\pdf-stage\data | Out-Null
tar -xf Sources.tar.gz -C sdk
check
tar -xf Windows-x64.zip -C obs
check
$inc = (Get-ChildItem sdk -Recurse -Filter obs-module.h | Select-Object -First 1).DirectoryName
$bin = (Get-ChildItem obs -Recurse -Filter obs.dll | Select-Object -First 1).DirectoryName
@('#pragma once','#define OBS_RELEASE_CANDIDATE 0','#define OBS_BETA 0') | Set-Content "$inc\obsconfig.h" -Encoding ascii
$exports = dumpbin /nologo /exports "$bin\obs.dll"
check
@("LIBRARY obs.dll","EXPORTS") + @($exports | ForEach-Object {
  if ($_ -match '^\s+\d+\s+[\da-fA-F]+\s+[\da-fA-F]+\s+([a-zA-Z_]\w*)\s*$') { "    " + $Matches[1] }
}) | Set-Content obs.def -Encoding ascii
lib /nologo /machine:x64 /def:obs.def /out:obs.lib
check
$flags = @('/nologo','/O2','/std:c++20','/EHsc','/utf-8','/permissive-','/MD','/Zc:__cplusplus',"/I$inc")
cl @flags /LD pdf-stage.cpp obs.lib windowsapp.lib /link /out:pdf-stage.dll
check
cl @flags check.cpp obs.lib windowsapp.lib /link /out:check.exe
check
python sample.py
check
Copy-Item check.exe,pdf-stage.dll,test.pdf -Destination $bin
Push-Location $bin
.\check.exe
check
Pop-Location
Copy-Item pdf-stage.dll package\pdf-stage
Copy-Item GUIDE.txt package\pdf-stage\data
Get-FileHash package\pdf-stage\pdf-stage.dll
