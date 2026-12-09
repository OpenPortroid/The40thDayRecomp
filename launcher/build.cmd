@echo off
rem Builds one launcher EXE. Mask Creator uses the installed WebView2 Runtime.
rem Uses Roslyn from Visual Studio / Build Tools or AO40_CSC.
setlocal
cd /d "%~dp0"

set "CSC=%AO40_CSC%"
if not defined CSC for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -find MSBuild\**\Roslyn\csc.exe 2^>nul`) do set "CSC=%%i"
if not defined CSC (
  echo [ERROR] Roslyn csc.exe not found. Install the Visual Studio C# build tools or set AO40_CSC.
  exit /b 1
)

set "FW=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319"
if not exist bin mkdir bin
set "OUTPUT=bin"
if not "%~2"=="" set "OUTPUT=%~2"
if not exist "%OUTPUT%" mkdir "%OUTPUT%" || exit /b 1
set "FXC_RESOURCE="
if not "%~3"=="" set FXC_RESOURCE=-resource:"%~3",AO40Launcher.ao40_d3dcompiler_47.dll
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\build_version.ps1 -Output "%OUTPUT%\BuildVersion.cs" -Tag "%~1"
if errorlevel 1 exit /b 1
set "MASK=bin\mask-host"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\prepare_webview2.ps1 -Destination "%MASK%"
if errorlevel 1 exit /b 1

"%CSC%" -nologo -noconfig -nostdlib -target:winexe -platform:x64 -optimize+ -utf8output ^
  -out:"%MASK%\AO40MaskCreator.exe" -win32icon:res\app.ico ^
  -r:"%FW%\mscorlib.dll" -r:"%FW%\System.dll" -r:"%FW%\System.Core.dll" -r:"%FW%\System.Xaml.dll" ^
  -r:"%FW%\System.Web.Extensions.dll" ^
  -r:"%FW%\WPF\WindowsBase.dll" -r:"%FW%\WPF\PresentationCore.dll" -r:"%FW%\WPF\PresentationFramework.dll" ^
  -r:"%MASK%\Microsoft.Web.WebView2.Core.dll" -r:"%MASK%\Microsoft.Web.WebView2.Wpf.dll" ^
  mask_host\*.cs
if errorlevel 1 exit /b 1

"%CSC%" -nologo -noconfig -nostdlib -target:winexe -platform:anycpu -optimize+ -utf8output ^
  -out:"%OUTPUT%\ArmyOfTwo40thDayLauncher.exe" -win32icon:res\app.ico ^
  -r:"%FW%\mscorlib.dll" -r:"%FW%\System.dll" -r:"%FW%\System.Core.dll" ^
  -r:"%FW%\System.Drawing.dll" -r:"%FW%\System.Windows.Forms.dll" ^
  -r:"%FW%\System.IO.Compression.dll" -r:"%FW%\System.IO.Compression.FileSystem.dll" ^
  -r:"%FW%\System.Web.Extensions.dll" ^
  -resource:res\bg.jpg,AO40Launcher.bg.jpg -resource:res\bg_dim.jpg,AO40Launcher.bg_dim.jpg ^
  -resource:res\app.ico,AO40Launcher.app.ico ^
  -resource:"%MASK%\AO40MaskCreator.exe",AO40Launcher.MaskCreator/AO40MaskCreator.exe ^
  -resource:"%MASK%\Microsoft.Web.WebView2.Core.dll",AO40Launcher.MaskCreator/Microsoft.Web.WebView2.Core.dll ^
  -resource:"%MASK%\Microsoft.Web.WebView2.Wpf.dll",AO40Launcher.MaskCreator/Microsoft.Web.WebView2.Wpf.dll ^
  -resource:"%MASK%\WebView2Loader.dll",AO40Launcher.MaskCreator/WebView2Loader.dll ^
  -resource:masks\index.html,AO40Launcher.MaskCreator/editor/index.html ^
  -resource:masks\localization.js,AO40Launcher.MaskCreator/editor/localization.js ^
  -resource:masks\app.js,AO40Launcher.MaskCreator/editor/app.js ^
  -resource:masks\shapes.js,AO40Launcher.MaskCreator/editor/shapes.js ^
  -resource:masks\preview3d.js,AO40Launcher.MaskCreator/editor/preview3d.js ^
  %FXC_RESOURCE% ^
  src\*.cs "%OUTPUT%\BuildVersion.cs"
if errorlevel 1 exit /b 1
echo Built %OUTPUT%\ArmyOfTwo40thDayLauncher.exe
