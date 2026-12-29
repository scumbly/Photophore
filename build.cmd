@echo off
setlocal
cd /d "%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist build mkdir build
set CF=/nologo /utf-8 /std:c++17 /O1 /GL /Gy /GS /guard:cf /W4 /MT /EHs-c- /GR- /DUNICODE /D_UNICODE /Fobuild\
set LF=/link /LTCG /OPT:REF /OPT:ICF /guard:cf
if "%1"=="probe" (
  rc /nologo /fobuild\probe.res src\probe.rc || exit /b 1
  cl %CF% src\probe.cpp src\lights.cpp build\probe.res /Febuild\probe.exe %LF% cfgmgr32.lib hid.lib advapi32.lib user32.lib || exit /b 1
  exit /b 0
)
if "%1"=="icon" (
  cl %CF% src\makeicon.cpp src\squid.cpp /Febuild\makeicon.exe %LF% gdiplus.lib gdi32.lib user32.lib ole32.lib || exit /b 1
  build\makeicon.exe res\photophore.ico
  exit /b
)
set OUT=Photophore
if "%1"=="test" (
  set CF=%CF% /DPHOTOPHORE_TEST
  set OUT=PhotophoreTest
)
rc /nologo /fobuild\photophore.res src\photophore.rc || exit /b 1
cl %CF% src\main.cpp src\picker.cpp src\calls.cpp src\squid.cpp src\setup.cpp src\lights.cpp build\photophore.res /Febuild\%OUT%.exe %LF% /SUBSYSTEM:WINDOWS cfgmgr32.lib hid.lib advapi32.lib user32.lib gdi32.lib gdiplus.lib shell32.lib shlwapi.lib ole32.lib || exit /b 1
