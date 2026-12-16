# Run after launcher/build.cmd. Load the assembly without starting the launcher.
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path (Join-Path $PSScriptRoot '..\bin\ArmyOfTwo40thDayLauncher.exe')).Path
$type = [Reflection.Assembly]::Load([IO.File]::ReadAllBytes($exe)).GetType('AO40Launcher.Playtime', $true)
$flags = [Reflection.BindingFlags]'NonPublic,Static'
$file = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + '.playtime')
$type.GetField('storePath', $flags).SetValue($null, $file)
$add = $type.GetMethod('Add', $flags)

function Test-TimeWrite([long]$seconds, [bool]$expected) {
    if ($add.Invoke($null, @($seconds)) -ne $expected) {
        throw "Unexpected result adding $seconds seconds"
    }
}

try {
    Test-TimeWrite 42 $true
    Test-TimeWrite 18 $true
    $lock = [IO.File]::Open($file, 'Open', 'ReadWrite', 'None')
    try { Test-TimeWrite 60 $false } finally { $lock.Dispose() }
    if ([IO.File]::ReadAllText($file) -ne '60') { throw 'Lost existing total' }
    Test-TimeWrite 120 $true
    if ([IO.File]::ReadAllText($file) -ne '180') { throw 'Retry failed' }
    foreach ($value in 'invalid', '9223372036854775807', '-2') {
        [IO.File]::WriteAllText($file, $value)
        Test-TimeWrite 1 $false
        if ([IO.File]::ReadAllText($file) -ne $value) { throw 'Overwrote invalid total' }
    }
    Write-Output 'Playtime checks passed'
} finally {
    [IO.File]::Delete($file)
    [IO.File]::Delete($file + '.tmp')
}
