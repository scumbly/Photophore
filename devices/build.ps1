# SPDX-License-Identifier: GPL-2.0-or-later
# Compiles OpenRGB's device drivers into build\PhotophoreDevices.exe, unmodified except for the fixes below.
# Run through build.cmd, which sets up the compiler. Only changed files are rebuilt.
param([switch]$Test)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
Set-Location $root
$o = 'third_party\openrgb'
if (-not (Test-Path "$o\OpenRGB.pro") -or -not (Test-Path 'third_party\hidapi\windows\hid.c') -or -not (Test-Path 'third_party\cpp-httplib\httplib.h')) {
    throw 'Submodules are missing. Run: git submodule update --init'
}
$obj = 'build\devices'
New-Item -ItemType Directory -Force $obj | Out-Null

# Files named _Linux, _MacOS etc. are for those systems unless they also say _Windows.
$drivers = Get-ChildItem "$o\Controllers" -Recurse -Filter *.cpp | Where-Object {
    ($_.BaseName -notmatch '_(Linux|MacOS|FreeBSD)' -or $_.BaseName -match '_Windows') -and
    # Hue's libraries have licenses that can't be combined with OpenRGB's GPL-2.0-only files.
    $_.FullName -notmatch '\\PhilipsHueController\\'
} | ForEach-Object { $_.FullName.Substring($root.TrimEnd('\').Length + 1) }

$core = @('RGBController\RGBControllerKeyNames',
    'KeyboardLayoutManager\KeyboardLayoutManager', 'DetectionManager', 'StringUtils', 'JsonUtils',
    'i2c_smbus\i2c_smbus', 'i2c_smbus\Windows\i2c_smbus_nvapi',
    'i2c_smbus\Windows\i2c_smbus_pawnio', 'super_io\super_io_pawnio', 'wmi\wmi',
    'serial_port\serial_port', 'serial_port\find_usb_serial_port_win', 'net_port\net_port',
    'SPDAccessor\DDR4DirectAccessor', 'SPDAccessor\DDR5DirectAccessor', 'SPDAccessor\SPDAccessor',
    'dmiinfo\dmiinfo', 'interop\DeviceGuard', 'interop\DeviceGuardLock', 'interop\DeviceGuardManager', 'MathUtils', 'qt\hsv', 'SPDAccessor\SPDDetector', 'SPDAccessor\SPDWrapper') | ForEach-Object { "$o\$_.cpp" }
# Compiles a copy of one of OpenRGB's files with some text replaced.
function Get-FixedCopy([string]$file, [string[]]$pairs) {
    $text = [IO.File]::ReadAllText("$root\$o\$file")
    for ($i = 0; $i -lt $pairs.Count; $i += 2) {
        $fixed = $text -replace $pairs[$i], $pairs[$i + 1]
        if ($fixed -eq $text) { throw "$file has changed. Check whether it still needs fixing: $($pairs[$i])" }
        $text = $fixed
    }
    $copy = "$obj\$(Split-Path $file -Leaf)"
    if (-not (Test-Path $copy) -or [IO.File]::ReadAllText("$root\$copy") -ne $text) { [IO.File]::WriteAllText("$root\$copy", $text) }
    $copy
}
# This version never wakes the thread that repeats the color for devices that would otherwise drop it.
$core += Get-FixedCopy 'RGBController\RGBController.cpp' @(
    '(void RGBController::UpdateLEDsInternal\(\)\s*\{\s*)CallFlag_UpdateLEDs = true;', '$1QueueDeviceCall(CallFlag_UpdateLEDs);')
# A reply from the network with a field of the wrong type ended the program.
$wiz = 'Controllers\PhilipsWizController\PhilipsWizController.cpp'
# So did one that was too short, and a connection closed halfway made it wait forever.
$kasa = 'Controllers\KasaSmartController\KasaSmartController.cpp'
$drivers = @($drivers | Where-Object { $_ -ne "$o\$wiz" -and $_ -ne "$o\$kasa" }) +
    (Get-FixedCopy $wiz @('= result\["(\w+)"\];', '= result["$1"].is_string() ? result["$1"].get<std::string>() : std::string();')) +
    (Get-FixedCopy $kasa @(
        'received_length \+= (port\.tcp_listen\([^;]*\));', 'int more = $1; if(more <= 0) { delete[] receive_buffer; return false; } received_length += more;',
        'if\(received_length > 0\)', 'if(received_length > sizeof(uint32_t))'))
$own = Get-ChildItem devices\*.cpp | Where-Object Name -ne 'pch.cpp' | ForEach-Object { "devices\$($_.Name)" }
$gpu = @("$o\i2c_smbus\Windows\i2c_smbus_amdadl.cpp", "$o\dependencies\NVFC\nvapi.cpp")
$c = @("$o\scsiapi\scsiapi_windows.c", 'third_party\hidapi\windows\hid.c')
if ($Test) {                                             # pretend devices instead of real ones
    $own = @($own | Where-Object { $_ -notmatch "main" }) + "devices\test\simulate.cpp"
    $c = @($c | Where-Object { $_ -notmatch "hid.c" })
}

# cpp-httplib is a newer copy than OpenRGB's, for its security fixes. devices\e131.h stands in for libe131.
$inc = @('devices', 'third_party\cpp-httplib', 'third_party\hidapi\hidapi', 'third_party\hidapi\windows', $o) +
    (@('RGBController', 'KeyboardLayoutManager', 'hidapi_wrapper', 'i2c_smbus', 'i2c_smbus\Windows', 'net_port', 'pci_ids',
       'scsiapi', 'serial_port', 'super_io', 'SPDAccessor', 'SuspendResume', 'wmi', 'interop',
       'dmiinfo', 'qt', 'dependencies\CRCpp', 'dependencies\display-library\include', 'dependencies\json', 'dependencies\stb',
       'dependencies\libusb-1.0.27\include', 'dependencies\mdns', 'dependencies\NVFC', 'dependencies\PawnIO') | ForEach-Object { "$o\$_" }) +
    (Get-ChildItem "$o\Controllers" -Recurse -Directory | Where-Object { Test-Path "$($_.FullName)\*.h" } |
        ForEach-Object { $_.FullName.Substring($root.TrimEnd('\').Length + 1) })
$flags = @('/nologo', '/c', '/utf-8', '/O1', '/Gy', '/Gw', '/GS', '/guard:cf', '/MT', '/w', '/FS',
    '/DWIN32', '/D_MBCS', '/D_CRT_SECURE_NO_WARNINGS', '/D_WINSOCK_DEPRECATED_NO_WARNINGS', '/DWIN32_LEAN_AND_MEAN',
    '/DHID_HOTPLUG_ENABLED=0', '/DPawnIOLib_EXPORTS', '/DVERSION_STRING=\"1.0\"', '/DGIT_COMMIT_ID=\"\"',
    '/DGIT_COMMIT_DATE=\"\"', '/DGIT_BRANCH=\"\"', '/DBUILDDATE_STRING=\"\"') + ($inc | ForEach-Object { "/I$_" })
$cxx = @('/std:c++17', '/EHsc', '/bigobj')

function Invoke-Compiler([string[]]$options, [string[]]$files, [switch]$Pch) {
    $todo = @($files | Where-Object {
        $t = "$obj\$([IO.Path]::GetFileNameWithoutExtension($_)).obj"
        -not (Test-Path $t) -or (Get-Item $t).LastWriteTime -lt (Get-Item $_).LastWriteTime })
    if (-not $todo) { return }
    Write-Output "Compiling $($todo.Count) files"
    $rsp = "$obj\cl.rsp"
    # Leave some of the processor free: this is a long build.
    $jobs = [Math]::Max(1, [int]([Environment]::ProcessorCount * 0.65))
    ($flags + $options + "/MP$jobs" + "/Fo$obj\" + $todo) | Set-Content $rsp -Encoding ascii
    & cl "@$rsp" | Where-Object { $_ -match 'error|fatal' }
    $script:failed = $script:failed -or $LASTEXITCODE
}
$failed = $false
$pch = "$obj\pch.pch"
if (-not (Test-Path $pch) -or (Get-Item $pch).LastWriteTime -lt (Get-Item devices\pch.h).LastWriteTime) {
    Remove-Item "$obj\*.obj"
    & cl @flags @cxx /Ycpch.h "/Fp$pch" "/Fo$obj\" devices\pch.cpp
    if ($LASTEXITCODE) { exit 1 }
}
$e131 = "$obj\RGBController_E131.obj"
if ((Test-Path $e131) -and (Get-Item $e131).LastWriteTime -lt (Get-Item devices\e131.h).LastWriteTime) { Remove-Item $e131 }
Invoke-Compiler ($cxx + @('/Yupch.h', '/FIpch.h', "/Fp$pch")) ($drivers + $core + $own)
Invoke-Compiler @('/UWIN32_LEAN_AND_MEAN', '/Dhid_enumerate=hidapi_enumerate') $c
# The graphics driver libraries load through core.cpp.
Invoke-Compiler ($cxx + @('/FIgpuload.h')) $gpu
if ($failed) { exit 1 }

& rc /nologo /fo"$obj\devices.res" devices\devices.rc
$name = if ($Test) { 'PhotophoreDevicesTest' } else { 'PhotophoreDevices' }
$objs = ($drivers + $core + $own + $gpu + $c + 'devices\pch.cpp') | ForEach-Object { "$obj\$([IO.Path]::GetFileNameWithoutExtension($_)).obj" }
($objs + "$obj\devices.res" + @("/OUT:build\$name.exe", "/MAP:$obj\$name.map", '/nologo', '/OPT:REF', '/OPT:ICF', '/guard:cf', '/DEPENDENTLOADFLAG:0x800', '/SUBSYSTEM:WINDOWS', '/ENTRY:mainCRTStartup',
    "$o\dependencies\libusb-1.0.27\VS2019\MS64\static\libusb-1.0.lib",
    'cfgmgr32.lib', 'hid.lib', 'setupapi.lib', 'advapi32.lib', 'user32.lib', 'shell32.lib', 'ole32.lib', 'oleaut32.lib',
    'wbemuuid.lib', 'ws2_32.lib', 'iphlpapi.lib', 'winmm.lib')) | Set-Content "$obj\link.rsp" -Encoding ascii
& link "@$obj\link.rsp"
exit $LASTEXITCODE
