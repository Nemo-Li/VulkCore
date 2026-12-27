param([ValidateSet('Debug','Release')][string] $Configuration = 'Release')
$ErrorActionPreference = 'Stop'

function Get-EngineObjects {
    $objects = @{}
    Get-ChildItem build/windows -Directory -Filter 'vulkcore*.dir' | ForEach-Object {
        $dir = Join-Path $_.FullName $Configuration
        if (Test-Path $dir) {
            Get-ChildItem $dir -Filter '*.obj' -Recurse | ForEach-Object {
                $objects[$_.FullName] = $_.LastWriteTimeUtc.Ticks
            }
        }
    }
    return $objects
}

function Test-SingleRebuild([string] $Path, [string] $Target) {
    $preset = 'windows-' + $Configuration.ToLowerInvariant()
    $exe = "build/windows/$Configuration/vulkcore.exe"
    $source = Get-Item -LiteralPath $Path
    $object = Join-Path $PWD "build/windows/$Target.dir/$Configuration/$($source.BaseName).obj"
    $original = $source.LastWriteTimeUtc
    $before = Get-EngineObjects
    $linkTime = (Get-Item $exe).LastWriteTimeUtc
    $touch = [DateTime]::UtcNow
    try {
        $source.LastWriteTimeUtc = $touch
        cmake --build --preset $preset --target VulkCore --parallel 4
        if ($LASTEXITCODE) { throw 'Incremental build failed' }
    } finally {
        $source.Refresh()
        if ($source.LastWriteTimeUtc -eq $touch) { $source.LastWriteTimeUtc = $original }
    }
    $after = Get-EngineObjects
    $changed = @($after.Keys | Where-Object { $after[$_] -ne $before[$_] })
    if ($changed.Count -ne 1 -or $changed[0] -ne $object) {
        throw "Unexpected rebuild set ($($changed.Count)): $changed"
    }
    if ((Get-Item $exe).LastWriteTimeUtc -le $linkTime) { throw 'VulkCore was not relinked' }
    Write-Output "Recompiled only $changed and relinked VulkCore."
}

Push-Location (Join-Path $PSScriptRoot '..')
try {
    Test-SingleRebuild 'src/Simulation/TransformSystem.cpp' 'vulkcore_simulation'
    Test-SingleRebuild 'src/Editor/GameEditor.cpp' 'vulkcore_editor'
} finally {
    Pop-Location
}
