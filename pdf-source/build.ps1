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
@'
LIBRARY obs.dll
EXPORTS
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
