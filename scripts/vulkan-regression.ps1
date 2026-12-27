param([Parameter(Mandatory)][string] $OutputDirectory)
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
    $model = 'assets/models/local/local_sbfres/Obj_TreeBroadleaf_A.sbfres'
    & ./build/windows/Release/vulkcore_editor_runtime_smoke.exe "$out/editor" assets/terrain $model > "$out/editor.log" 2> "$out/editor.err"
    if ($LASTEXITCODE) { throw "Vulkan editor regression failed. See $out/editor.err" }
    $lines = Get-Content "$out/editor.log"
    if (($lines -match '^Backend shadows=1 effects=1 generation=[1-9]').Count -lt 3) {
        throw 'Expected shadows and a realtime effect after resize, load failure and retry'
    }
    if (!($lines -match '^Frame patches=.* preview=[1-9]')) { throw 'Missing preview draws' }
    if ($lines -match '^Capture .*warnings=[1-9]') { throw 'Unexpected resource warnings' }
    if (Select-String -Path "$out/editor.err" -Quiet -Pattern 'Validation Error|VUID-|validation layer \[error\]') {
        throw 'Vulkan validation error'
    }

    Add-Type -AssemblyName System.Drawing
    foreach ($name in 'resized', 'recovered', 'reloaded', 'preview', 'edited', 'viewer') {
        $image = [Drawing.Bitmap]::FromFile("$out/editor/$name.png")
        try {
            $width = if ($name -eq 'resized') { 960 } else { 1280 }
            if ($image.Width -ne $width -or $image.Height -ne $width * 9 / 16) {
                throw "Wrong swapchain extent in $name.png"
            }
            Write-Output "$name.png $($image.Width)x$($image.Height)"
        } finally {
            $image.Dispose()
        }
    }
    $lines -match 'passed$'
} finally {
    Pop-Location
}
