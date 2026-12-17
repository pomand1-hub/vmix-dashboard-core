# Run in a Visual Studio x64 developer shell with Windows SDK 26100.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
function check { if ($LASTEXITCODE -ne 0) { throw "Build command failed: $LASTEXITCODE" } }
function fetchFile($name,$digest) {
  $url = "https://github.com/obsproject/obs-studio/releases/download/32.2.2/OBS-Studio-32.2.2-$name"
  curl.exe -fLsS --retry 3 -o $name $url
  check
  if ((Get-FileHash $name -Algorithm SHA256).Hash -ne $digest) { throw "Invalid hash: $name" }
}
fetchFile 'Sources.tar.gz' 'ec81fb66b03e75ddb3076b576f62679c39262e0e9960cef3e17a40dc5d68e6b4'
fetchFile 'Windows-x64.zip' '4d6e40e3ab155f56b30de517380566a206d74b63cdf5ad49aa596924768f97e1'
New-Item -ItemType Directory -Force -Path sdk,obs,package\ppt-stage\data,package\ppt-stage\bin\64bit | Out-Null
tar -xf Sources.tar.gz -C sdk
check
tar -xf Windows-x64.zip -C obs
check
$inc = (Get-ChildItem sdk -Recurse -Filter obs-module.h | Select-Object -First 1).DirectoryName
$bin = (Get-ChildItem obs -Recurse -Filter obs.dll | Select-Object -First 1).DirectoryName
@('#pragma once','#define OBS_RELEASE_CANDIDATE 0','#define OBS_BETA 0') | Set-Content "$inc\obsconfig.h" -Encoding ascii
@'
LIBRARY obs.dll
EXPORTS
bfree
obs_find_module_file
obs_source_active
obs_properties_add_bool
obs_data_get_bool
obs_data_set_default_bool
obs_enum_input_types2
blog
gs_draw_sprite
gs_effect_get_param_by_name
gs_effect_set_texture_srgb
gs_enable_framebuffer_srgb
gs_framebuffer_srgb_enabled
gs_texture_create
gs_texture_destroy
obs_data_create
obs_data_get_int
obs_data_get_string
obs_data_release
obs_data_set_default_int
obs_data_set_int
obs_data_set_string
obs_enter_graphics
obs_get_version
obs_hotkey_register_source
obs_hotkey_unregister
obs_init_module
obs_leave_graphics
obs_open_module
obs_properties_add_button2
obs_properties_add_int
obs_properties_add_list
obs_properties_add_path
obs_properties_add_text
obs_properties_create
obs_properties_destroy
obs_properties_get
obs_property_button_clicked
obs_property_description
obs_property_list_add_int
obs_register_source_s
obs_shutdown
obs_source_create
obs_source_get_display_name
obs_source_get_settings
obs_source_properties
obs_source_release
obs_source_save
obs_source_send_mouse_click
obs_source_update_properties
obs_startup
obs_wait_for_destroy_queue
'@ | Set-Content obs.def -Encoding ascii
lib /nologo /machine:x64 /def:obs.def /out:obs.lib
check
$flags = @('/nologo','/O2','/std:c++20','/EHsc','/utf-8','/permissive-','/MD','/Zc:__cplusplus',"/I$inc")
cl @flags /LD ppt-stage.cpp obs.lib windowsapp.lib ole32.lib /link /out:ppt-stage.dll
check
cl @flags check.cpp obs.lib windowsapp.lib ole32.lib /link /out:check.exe
check
& "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /platform:x64 /target:exe /out:PptStageConvert.exe /r:Microsoft.CSharp.dll Convert.cs
check
Copy-Item PptStageConvert.exe,GUIDE.txt package\ppt-stage\data
Copy-Item ppt-stage.dll package\ppt-stage
Copy-Item 'ppt-stage.dll' -Destination 'package\ppt-stage\bin\64bit\ppt-stage.dll'
Get-FileHash package\ppt-stage\ppt-stage.dll
if (-not (Test-Path "$env:ProgramFiles\LibreOffice\program\soffice.com")) {
  $url = 'https://download.documentfoundation.org/libreoffice/stable/26.8.3/win/x86_64/LibreOffice_26.8.3_Win_x86-64.msi'
  curl.exe -fsSL --max-time 135 --retry 1 -o office.msi $url
  check
  if ((Get-FileHash office.msi).Hash -ne '0E6918C273EABBDBBD800EE0DACBBF130A14C13C2E4CEC861B06DD59E015BF94') { throw 'Wrong LibreOffice hash' }
  $msi = Start-Process msiexec.exe -ArgumentList '/i office.msi /qn /norestart' -Wait -PassThru
  if ($msi.ExitCode -notin 0,3010) { throw "LibreOffice setup: $($msi.ExitCode)" }
}
python -m pip install --quiet python-pptx==1.0.2
check
python sample.py
check
& "$env:ProgramFiles\LibreOffice\program\soffice.com" --headless --convert-to 'ppt:MS PowerPoint 97' '발표 예제.pptx'
check
function testDeck($folder) {
  Copy-Item check.exe,ppt-stage.dll,'발표 예제.pptx','발표 예제.ppt' -Destination $folder
  New-Item -ItemType Directory -Force "$folder\data" | Out-Null
  Copy-Item PptStageConvert.exe "$folder\data"
  Push-Location $folder
  .\data\PptStageConvert.exe "$pwd\발표 예제.pptx" "$pwd\slides.pdf" 2
  check
  .\check.exe
  check
  .\check.exe ppt
  check
  Pop-Location
}
testDeck $bin
curl.exe -fsSL --retry 2 -o obs33.zip https://github.com/obsproject/obs-studio/releases/download/33.0.3/OBS-Studio-33.0.3-Windows-x64.zip
check
if ((Get-FileHash obs33.zip).Hash -ne '18a68c325adbda6f6082d5281021a8d1e35a6432842800618e8690b71925c107') {throw 'Wrong OBS hash'}
mkdir obs33
tar -xf obs33.zip -C obs33
check
testDeck (Get-ChildItem obs33 -Recurse -Filter obs.dll | Select-Object -First 1).DirectoryName
