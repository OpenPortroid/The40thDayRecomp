# Load the launcher without running its entry point or starting either game mode.
param([string]$Launcher = "$PSScriptRoot\..\bin\ArmyOfTwo40thDayLauncher.exe")
$ErrorActionPreference = 'Stop'
$assembly = [Reflection.Assembly]::Load([IO.File]::ReadAllBytes((Resolve-Path $Launcher).Path))
$settings = [Activator]::CreateInstance($assembly.GetType('AO40Launcher.Settings', $true))
$offer = $assembly.GetType('AO40Launcher.Game', $true).GetMethod('OfferShaderPrecompile')
$temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$name = 'ao40-shaders-' + [guid]::NewGuid().ToString()
$root = (New-Item -ItemType Directory -Path (Join-Path $temp $name)).FullName

function Test-ShaderOffer([string]$arguments, [bool]$expected) {
    $settings['extra_args'] = $arguments
    if ($offer.Invoke($null, @($exe, $settings)) -ne $expected) {
        throw "Expected offer=$expected with '$arguments'"
    }
    Write-Output "PASS '$arguments' offer=$expected"
}

try {
    $settings['game_data_root'] = $root
    $exe = "$root\dummy.exe"
    $cache = (New-Item -ItemType Directory -Path "$root\shader_cache").FullName
    Set-Content $exe dummy
    Set-Content "$root\shader_prewarm.bin" ('A' * 15)
    Test-ShaderOffer '' $true
    Test-ShaderOffer '--versus' $false

    Set-Content "$cache\test.dxbc" x
    Set-Content "$cache\startup.ready" x
    Test-ShaderOffer '' $false
    Set-Content "$cache\pipelines_mp.bin" ('B' * 15)
    Test-ShaderOffer '' $true
    Test-ShaderOffer '--versus' $true
    Test-ShaderOffer '--versus=on' $true
    Test-ShaderOffer '--versus=false' $true
    Test-ShaderOffer '--no-versus' $true
    Test-ShaderOffer '--test="x --versus y"' $true
    Test-ShaderOffer '--versus --ao2_native_gpu_startup_precompile=false' $false

    Set-Content "$cache\startup_mp.ready" x
    Test-ShaderOffer '--versus' $false
    Test-ShaderOffer '' $false
    Set-Content "$root\shader_prewarm_mp.bin" ('C' * 15)
    (Get-Item "$root\shader_prewarm_mp.bin").LastWriteTimeUtc = [datetime]::UtcNow.AddMinutes(1)
    Test-ShaderOffer '--versus' $true
    Test-ShaderOffer '' $true
} finally {
    $resolved = (Resolve-Path -LiteralPath $root).Path
    if ($resolved -eq (Join-Path $temp $name)) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
