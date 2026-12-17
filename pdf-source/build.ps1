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
New-Item -ItemType Directory -Force -Path sdk,obs,package\pdf-stage\data,package\pdf-stage\bin\64bit | Out-Null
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
config_get_string
obs_data_array_release
obs_data_create_from_json
obs_data_get_array
obs_enum_hotkey_bindings
obs_hotkey_binding_get_hotkey_id
obs_hotkey_binding_get_key_combination
obs_hotkey_inject_event
obs_hotkey_load
obs_hotkey_load_bindings
obs_hotkey_register_frontend
obs_source_get_proc_handler
obs_source_get_ref
obs_source_get_unversioned_id
obs_source_removed
obs_source_remove
obs_group_from_source
obs_scene_from_source
obs_scene_enum_items
obs_scene_add
obs_scene_create
obs_scene_release
obs_scene_get_source
obs_sceneitem_visible
obs_sceneitem_set_visible
obs_sceneitem_get_source
proc_handler_add
proc_handler_call
obs_source_active
obs_properties_add_bool
obs_data_get_bool
obs_data_set_bool
obs_reset_video
obs_reset_audio
obs_get_total_frames
obs_source_update
obs_source_inc_active
obs_source_dec_active
obs_source_inc_showing
obs_source_dec_showing
obs_property_get_type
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
gs_texture_map
gs_texture_unmap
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
$api = (Get-ChildItem sdk -Recurse -Filter obs-frontend-internal.hpp | Select-Object -First 1).DirectoryName
# Supply stub implementations of unused frontend calls in the UI test only.
$shim = Get-Content "$api\obs-frontend-internal.hpp" -Raw
$shim = $shim.Replace(') = 0;',') { return {}; }')
$shim = $shim -replace '(virtual void\s+\w+\([^)]*\)) \{ return \{\}; \}', '$1 {}'
$shim | Set-Content test_frontend.hpp
@'
LIBRARY obs-frontend-api.dll
EXPORTS
obs_frontend_get_current_scene
obs_frontend_get_main_window
obs_frontend_get_profile_config
obs_frontend_get_user_config
obs_frontend_add_event_callback
obs_frontend_remove_event_callback
'@ | Set-Content front.def -Encoding ascii
# The internal test callback setter uses C++ linkage.
$symbol = (dumpbin /exports "$bin\obs-frontend-api.dll" | Select-String 'obs_frontend_set_callbacks_internal' | Select-Object -First 1).Line.Trim() -split '\s+'
$symbol[3] | Add-Content front.def
lib /nologo /machine:x64 /def:front.def /out:front.lib
check
curl.exe -fsSL --retry 2 -o qt.zip https://github.com/obsproject/obs-deps/releases/download/2026-07-15/windows-deps-qt6-2026-07-15-x64.zip
check
if ((Get-FileHash qt.zip).Hash -ne '7c7f985711d80467bdc1795b6592275a27d5b0e5a2c7a61db1f2c1d08d6a5579') {throw 'Wrong Qt hash'}
mkdir qt
tar -xf qt.zip -C qt
check
$qt = (Get-ChildItem qt -Recurse -Filter Qt6Widgets.lib | Select-Object -First 1).Directory.Parent.FullName
curl.exe -fLsS --retry 2 -o pdfium.tgz https://github.com/bblanchon/pdfium-binaries/releases/download/chromium/8206/pdfium-win-x64.tgz
check
if ((Get-FileHash pdfium.tgz).Hash -ne '6b24b1d1247e2471ef90042546ec8500bffc3d6948b03c367bc148e87dd45489') { throw 'Wrong renderer hash' }
mkdir pdfium
tar -xf pdfium.tgz -C pdfium
check
$headers=(Get-ChildItem pdfium -Recurse -Filter fpdfview.h | Select-Object -First 1).DirectoryName
Copy-Item (Get-ChildItem pdfium -Recurse -Filter pdfium.dll | Select-Object -First 1).FullName pdf-stage-engine.dll
Copy-Item pdf-stage-engine.dll package\pdf-stage\data
Copy-Item -Recurse pdfium\licenses package\pdf-stage\data
$flags = @("/I$headers",'/nologo','/O2','/std:c++20','/EHsc','/utf-8','/permissive-','/MD','/Zc:__cplusplus','/DQT_NO_KEYWORDS','/DQT_NO_DEBUG',"/I$inc","/I$api","/I$qt\include","/I$qt\include\QtCore","/I$qt\include\QtGui","/I$qt\include\QtWidgets")
$libs = @('obs.lib','front.lib','windowsapp.lib',"$qt\lib\Qt6Core.lib","$qt\lib\Qt6Widgets.lib","$qt\lib\Qt6Gui.lib")
cl @flags /LD pdf-stage.cpp @libs /link /out:pdf-stage.dll
check
cl @flags check.cpp @libs /link /out:check.exe
check
Copy-Item GUIDE.txt package\pdf-stage\data
Copy-Item pdf-stage.dll package\pdf-stage
Copy-Item pdf-stage.dll package\pdf-stage\bin\64bit
Get-FileHash package\pdf-stage\pdf-stage.dll
python sample.py
check
function testDeck($folder) {
  Copy-Item check.exe,pdf-stage.dll,pdf-stage-engine.dll,test.pdf -Destination $folder
  Push-Location $folder
  .\check.exe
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

$folder = (Get-ChildItem obs33 -Recurse -Filter obs.dll | Select-Object -First 1).DirectoryName
cl @flags bench.cpp @libs psapi.lib ole32.lib /link /out:bench.exe
check
python deck.py
check
Copy-Item bench.exe,bench.pdf -Destination $folder
Push-Location $folder
$failures=@()
foreach ($width in 3840,1920) {
  .\bench.exe $width
  Write-Host "BENCH $width exit $LASTEXITCODE"
  if ($LASTEXITCODE -ne 0) { $failures += $width }
}
Pop-Location
if ($failures.Count) { throw "Failed measurement processes: $failures" }
