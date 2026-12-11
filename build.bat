@echo off
setlocal
set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo ERROR: vcvars64.bat not found.
  exit /b 1
)

call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

cd /d "%~dp0"
if not exist "build\obj" mkdir "build\obj"
if not exist "publish" mkdir "publish"

set "CFLAGS=/nologo /std:c++17 /EHsc /O2 /MT /W3 /utf-8 /DUNICODE /D_UNICODE /I src"
set "LIBS=user32.lib gdi32.lib shell32.lib comdlg32.lib ole32.lib gdiplus.lib msimg32.lib"

rc /nologo /fo build\obj\app.res src\app.rc
if errorlevel 1 exit /b 1

cl %CFLAGS% /c src\main.cpp /Fobuild\obj\main.obj
if errorlevel 1 exit /b 1
cl %CFLAGS% /c src\capture.cpp /Fobuild\obj\capture.obj
if errorlevel 1 exit /b 1
cl %CFLAGS% /c src\floating.cpp /Fobuild\obj\floating.obj
if errorlevel 1 exit /b 1
cl %CFLAGS% /c src\scroll_capture.cpp /Fobuild\obj\scroll_capture.obj
if errorlevel 1 exit /b 1

link /nologo /SUBSYSTEM:WINDOWS /OUT:publish\ScreenCapPlus.exe ^
  build\obj\main.obj build\obj\capture.obj build\obj\floating.obj build\obj\scroll_capture.obj build\obj\app.res %LIBS%
if errorlevel 1 exit /b 1

echo.
echo Built: publish\ScreenCapPlus.exe
for %%F in (publish\ScreenCapPlus.exe) do echo Size: %%~zF bytes
endlocal
