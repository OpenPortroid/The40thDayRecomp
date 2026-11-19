param([Parameter(Mandatory = $true)][string]$Destination)

$ErrorActionPreference = 'Stop'
$version = '1.0.2903.40'
$source = $env:AO40_WEBVIEW2_SDK
$loader = $null
if (!$source) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        foreach ($install in (& $vswhere -products '*' -property installationPath)) {
            $candidate = Join-Path $install 'Common7\IDE\PrivateAssemblies'
            $native = Join-Path $install 'Common7\IDE\CommonExtensions\Microsoft\Markdown\runtimes\win-x64\native\WebView2Loader.dll'
            $core = Get-Item -LiteralPath (Join-Path $candidate 'Microsoft.Web.WebView2.Core.dll') -ErrorAction SilentlyContinue
            if ($core -and $core.VersionInfo.FileVersion -eq $version -and
                (Test-Path -LiteralPath (Join-Path $candidate 'Microsoft.Web.WebView2.Wpf.dll')) -and
                (Test-Path -LiteralPath $native)) {
                $source = $candidate
                $loader = $native
                break
            }
        }
    }
}

if ($source) {
    $managed = $source
    if (!$loader) { $loader = Join-Path $source 'WebView2Loader.dll' }
} else {
    $id = 'microsoft.web.webview2'
    $package = Join-Path $Destination "$id.$version"
    $managed = Join-Path $package 'lib\net462'
    $loader = Join-Path $package 'runtimes\win-x64\native\WebView2Loader.dll'
    if (!(Test-Path -LiteralPath $loader) -or !(Test-Path -LiteralPath (Join-Path $managed 'Microsoft.Web.WebView2.Wpf.dll'))) {
        New-Item -ItemType Directory -Path $Destination -Force | Out-Null
        $archive = "$package.zip"
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -UseBasicParsing -Uri "https://api.nuget.org/v3-flatcontainer/$id/$version/$id.$version.nupkg" -OutFile $archive
        Expand-Archive -LiteralPath $archive -DestinationPath $package -Force
        Remove-Item -LiteralPath $archive
    }
}

$image = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $loader).Path)
$machine = [BitConverter]::ToUInt16($image, [BitConverter]::ToInt32($image, 60) + 4)
if ($machine -ne 0x8664) { throw "Mask Creator requires an x64 WebView2Loader.dll: $loader" }

New-Item -ItemType Directory -Path $Destination -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $managed 'Microsoft.Web.WebView2.Core.dll'), (Join-Path $managed 'Microsoft.Web.WebView2.Wpf.dll'), $loader -Destination $Destination -Force
