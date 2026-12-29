# SPDX-License-Identifier: GPL-2.0-or-later
# Packs what build.cmd made into build\Photophore-<version>.zip, for people who don't want to build it, and
# the complete source it was made from, submodules included, into build\Photophore-<version>-source.zip.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
[Console]::OutputEncoding = [Text.Encoding]::UTF8               # for git's file names
Add-Type -AssemblyName System.IO.Compression.FileSystem
$version = (Get-Item build\Photophore.exe).VersionInfo.ProductVersion
if (git status --porcelain) { throw 'Commit first: the source has to match the programs.' }

function New-Zip([string]$zip, [Collections.IDictionary]$files) {       # name in the zip -> file on disk
    if (Test-Path $zip) { Remove-Item $zip }
    $z = [IO.Compression.ZipFile]::Open("$PSScriptRoot\$zip", 'Create')
    try { foreach ($n in $files.Keys) { [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z, (Join-Path $PSScriptRoot $files[$n]), $n, 'Optimal') } }
    finally { $z.Dispose() }
    '{0}  {1:N1} MB  SHA-256 {2}' -f $zip, ((Get-Item $zip).Length / 1MB), (Get-FileHash $zip).Hash
}

# Licenses of everything that is compiled in.
$o = 'third_party\openrgb\dependencies'
$head = { param($file, $lines) (Get-Content $file -TotalCount $lines) -join "`r`n" }
$text = @"
Photophore $version
https://github.com/scumbly/Photophore

Photophore's own code is GPL-2.0-or-later. PhotophoreDevices.exe contains OpenRGB's drivers, some of which are
GPL-2.0 only, so as a whole it is GPL-2.0 only. See LICENSE.txt. There is no warranty.

The complete source, including OpenRGB, is in Photophore-$version-source.zip, next to this download at
https://github.com/scumbly/Photophore/releases/tag/v$version

OpenRGB         https://gitlab.com/CalcProgrammer1/OpenRGB       GPL-2.0-or-later and GPL-2.0-only
PawnIO modules  https://github.com/namazso/PawnIO.Modules        LGPL-2.1 (the .bin files, unmodified; see LGPL-2.1.txt)
libusb 1.0.27   https://github.com/libusb/libusb                 LGPL-2.1-or-later (see LGPL-2.1.txt)
mdns            https://github.com/mjansson/mdns                 public domain
NVFC            https://github.com/graphitemaster/NVFC           as distributed with OpenRGB

The others follow.
"@
$notices = [ordered]@{
    'HIDAPI'                     = Get-Content third_party\hidapi\LICENSE-bsd.txt -Raw
    'cpp-httplib'                = Get-Content third_party\cpp-httplib\LICENSE -Raw
    'JSON for Modern C++'        = "Copyright (c) 2013-2023 Niels Lohmann. MIT License, the same terms as cpp-httplib's above."
    'CRC++'                      = & $head "$o\CRCpp\CRC.h" 36
    'AMD Display Library'        = & $head "$o\display-library\include\adl_sdk.h" 21
}
foreach ($n in $notices.Keys) { $text += "`r`n`r`n---------------- $n ----------------`r`n`r`n" + $notices[$n].Trim() }
New-Item -ItemType Directory -Force build\package | Out-Null
$text | Set-Content build\package\THIRD-PARTY.txt -Encoding utf8
"@echo off`r`nstart `"`" `"%~dp0Photophore.exe`" --install" | Set-Content 'build\package\Install.cmd' -Encoding ascii

$files = [ordered]@{ 'Install.cmd' = 'build\package\Install.cmd'; 'Photophore.exe' = 'build\Photophore.exe'; 'PhotophoreDevices.exe' = 'build\PhotophoreDevices.exe' }
foreach ($m in 'SmbusI801', 'SmbusPIIX4', 'SmbusNCT6793', 'SmbusIntelSkylakeIMC', 'LpcIO', 'LedsValve') { $files["$m.bin"] = "build\$m.bin" }
$files['LICENSE.txt'] = 'LICENSE'
$files['LGPL-2.1.txt'] = 'res\SmbusI801-LICENSE.txt'
$files['THIRD-PARTY.txt'] = 'build\package\THIRD-PARTY.txt'
New-Zip "build\Photophore-$version.zip" $files

$source = [ordered]@{}
$modules = git config --file .gitmodules --get-regexp '\.path$' | ForEach-Object { ($_ -split ' ', 2)[1] }
foreach ($dir in @('.') + $modules) {
    $in = if ($dir -eq '.') { '' } else { "$dir/" }
    foreach ($f in (git -C $dir -c core.quotepath=off ls-files)) {
        if (Test-Path -LiteralPath "$in$f" -PathType Leaf) { $source["Photophore-$version/$in$f"] = "$in$f" }
        elseif ("$in$f" -notin $modules) { throw "$in$f is missing" }
    }
}
New-Zip "build\Photophore-$version-source.zip" $source
