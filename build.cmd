@echo off
rem Usage: build.cmd [sdk | pdb | codegen | pgo-gen | pgo-merge | release TAG avx1/avx2 OUTPUT]
rem   build.cmd           release build of port\ (out\build\win-amd64-release)
rem   build.cmd sdk       rexruntime from sdk\ (Release), copied next to the game - after changing the SDK
rem   build.cmd pdb       release with debug symbols
rem   build.cmd codegen   regenerate the recompiled code from port\assets\default.xex + default.xexp (TU3)
rem                       (after changing the manifest, default_functions.toml or midasm_hooks.toml)
rem   build.cmd codegen-mp the same for Versus, port\assets\AO3MPGame-XeReleaseLTCG.xex + .xexp -> port\mp
rem                       (ao40mp.exe, built next to ao40recomp.exe once port\mp\generated is there)
rem   build.cmd pgo-gen   instrumented build for profile-guided optimization (out\build\pgo-gen)
rem   build.cmd pgo-merge pgo\*.profraw -> pgo\ao40.profdata (every build uses it when it is there)
rem PGO: build.cmd pgo-gen, python tools\pgo.py (training runs, pgo\*.profraw), build.cmd pgo-merge, build.cmd.
rem This game has its own ReXGlue SDK sources in sdk\ (the SDK with the files of sdk_changes\ over
rem it: powershell -ExecutionPolicy Bypass -File sdk_changes\apply.ps1); rexruntime.dll is the one
rem in sdk\out\win-amd64\Release, built by "build.cmd sdk". port\rexglue holds the ReXGlue release the
rem port builds against and the codegen's rexglue.exe (the modified one, see sdk_changes\README.md).
rem Nothing is taken from the first game's port: the two games build on their own.
setlocal
set "ROOT=%~dp0"
set "GAME=%ROOT%port\out\build\win-amd64-release"
set "RUNTIME=%ROOT%sdk\out\win-amd64\Release\rexruntime.dll"
if /i "%~1"=="codegen" goto codegen
if /i "%~1"=="codegen-mp" goto codegen_mp
call :vcvars || exit /b 1
set "PATH=C:\Program Files\LLVM\bin;C:\Program Files\CMake\bin;%PATH%"
if /i "%~1"=="sdk" goto sdk
if /i "%~1"=="release-sdk" goto release_sdk
if /i "%~1"=="pgo-gen" goto pgo_gen
if /i "%~1"=="pgo-merge" goto pgo_merge
if /i "%~1"=="release" goto release
cd /d "%ROOT%port" || exit /b 1
if /i "%~1"=="pdb" (
  cmake --preset win-amd64-release "-DCMAKE_EXE_LINKER_FLAGS=-Wl,/debug" || exit /b 1
) else (
  cmake --preset win-amd64-release || exit /b 1
)
call :codegen_times
cmake --build --preset win-amd64-release || exit /b 1
rem The build copies the stock rexruntime.dll; the port needs the one built
rem from the modified SDK sources.
call :copy_runtime "%GAME%"
exit /b %errorlevel%

:release
if "%~2"=="" exit /b 1
if "%~4"=="" exit /b 1
if "%~3"=="avx1" (
  set "CPU_ARCH=x86-64-v2"
  set "AVX1=ON"
) else if "%~3"=="avx2" (
  set "CPU_ARCH=x86-64-v3"
  set "AVX1=OFF"
) else (
  exit /b 1
)
cd /d "%ROOT%port" || exit /b 1
cmake --preset win-amd64-release -B "%~4" "-DAO40_RELEASE_TAG=%~2" "-DAO2_CPU_ARCH=%CPU_ARCH%" -DAO40_AVX1=%AVX1% || exit /b 1
cmake --build "%~4" || exit /b 1
call :copy_runtime "%~4"
if errorlevel 1 exit /b 1
copy /y "%ROOT%sdk\out\win-amd64\Release\rexgpu-xenos.dll" "%~4\rexgpu-xenos.dll" >nul
exit /b %errorlevel%

:release_sdk
cd /d "%ROOT%sdk" || exit /b 1
cmake --preset win-amd64 "-DCMAKE_C_FLAGS=-march=x86-64-v2" "-DCMAKE_CXX_FLAGS=-march=x86-64-v2" || exit /b 1
cmake --build out\build\win-amd64 --config Release --target rexruntime rexgpu-xenos
exit /b %errorlevel%

:sdk
if not exist "%ROOT%sdk\CMakePresets.json" (
  echo [ERROR] no SDK sources in sdk\: powershell -ExecutionPolicy Bypass -File sdk_changes\apply.ps1
  exit /b 1
)
cd /d "%ROOT%sdk" || exit /b 1
if not exist out\build\win-amd64\build.ninja (
  cmake --preset win-amd64 -DCMAKE_BUILD_TYPE=Release || exit /b 1
)
cmake --build out\build\win-amd64 --config Release --target rexruntime || exit /b 1
if exist "%GAME%" call :copy_runtime "%GAME%"
exit /b %errorlevel%

:copy_runtime
if not exist "%RUNTIME%" (
  echo [ERROR] %RUNTIME% is not built yet: build.cmd sdk
  exit /b 1
)
copy /y "%RUNTIME%" "%~1\rexruntime.dll" >nul
if errorlevel 1 (
  echo [ERROR] could not copy %RUNTIME% ^(close the game^)
  exit /b 1
)
exit /b 0

rem The instrumented build has a folder of its own; the game's DLLs and
rem files next to the exe are copied from the release build.
:pgo_gen
set "PGO=%ROOT%port\out\build\pgo-gen"
cd /d "%ROOT%port" || exit /b 1
cmake -S . -B out\build\pgo-gen -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ "-DCMAKE_PREFIX_PATH=%ROOT:\=/%port/rexglue/win-amd64" "-DCMAKE_CXX_FLAGS=-fprofile-instr-generate -DAO2_PGO_GENERATE" "-DCMAKE_EXE_LINKER_FLAGS=-fprofile-instr-generate" || exit /b 1
call :codegen_times
cmake --build out\build\pgo-gen --target ao40recomp || exit /b 1
call :copy_runtime "%PGO%" || exit /b 1
for %%f in (rexgpu-xenos.dll gamecontrollerdb.txt) do copy /y "%GAME%\%%f" "%PGO%\%%f" >nul
exit /b 0

:pgo_merge
llvm-profdata merge -o "%ROOT%pgo\ao40.profdata" "%ROOT%pgo\*.profraw" || exit /b 1
echo merged into pgo\ao40.profdata
exit /b 0

rem The recompiled code (port\generated) is only made by "build.cmd codegen".
rem The codegen's inputs get the time of its oldest output when they are
rem newer, or every build would run it again (several minutes): it leaves
rem unchanged outputs as they were and rewrites the manifest, and git
rem rewrites the manifest too. Run in port\.
:codegen_times
powershell -NoProfile -Command "$o = Get-ChildItem 'generated\default\*.cpp' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -First 1; if ($o) { foreach ($f in 'ao40recomp_manifest.toml', 'default_functions.toml', 'midasm_hooks.toml', 'assets\default.xex') { $i = Get-Item $f -ErrorAction SilentlyContinue; if ($i -and $i.LastWriteTime -gt $o.LastWriteTime) { try { $i.LastWriteTime = $o.LastWriteTime.AddSeconds(-1) } catch {} } } }"
powershell -NoProfile -Command "$o = Get-ChildItem 'mp\generated\default\*.cpp' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -First 1; if ($o) { foreach ($f in 'mp\ao40mp_manifest.toml', 'mp\mp_functions.toml', 'assets\AO3MPGame-XeReleaseLTCG.xex', 'assets\AO3MPGame-XeReleaseLTCG.xexp') { $i = Get-Item $f -ErrorAction SilentlyContinue; if ($i -and $i.LastWriteTime -gt $o.LastWriteTime) { try { $i.LastWriteTime = $o.LastWriteTime.AddSeconds(-1) } catch {} } } }"
exit /b 0

:codegen
cd /d "%ROOT%port" || exit /b 1
"%ROOT%port\rexglue\win-amd64\bin\rexglue.exe" codegen ao40recomp_manifest.toml || exit /b 1
python "%ROOT%tools\stack_access.py"
exit /b %errorlevel%

:codegen_mp
cd /d "%ROOT%port\mp" || exit /b 1
"%ROOT%port\rexglue\win-amd64\bin\rexglue.exe" codegen ao40mp_manifest.toml || exit /b 1
python "%ROOT%tools\stack_access.py" --mp
exit /b %errorlevel%

rem Sets up the x64 MSVC environment from any Visual Studio 2022 edition.
:vcvars
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
    if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
  )
)
if not defined VCVARS (
  echo [ERROR] Visual Studio 2022 with C++ tools not found
  exit /b 1
)
call "%VCVARS%" >nul || exit /b 1
exit /b 0
