param([Parameter(Mandatory=$true)][string]$Output, [string]$Tag)

$ErrorActionPreference = 'Stop'
if (!$Tag) {
    $commit = git rev-parse --short=12 HEAD
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $Tag = "local-$commit"
} elseif ($Tag -cnotmatch '\A(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)(?:-(?!stable\z)[a-z0-9][a-z0-9.-]*)?\z') {
    throw "Invalid release tag: $Tag"
}
[IO.File]::WriteAllText([IO.Path]::GetFullPath($Output), "[assembly: System.Reflection.AssemblyInformationalVersion(`"$Tag`")]`r`n")
