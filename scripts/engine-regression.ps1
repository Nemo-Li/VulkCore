param(
    [Parameter(Mandatory)][string] $OutputDirectory,
    [string] $ReferenceDirectory,
    [switch] $Benchmark,
    [switch] $Stages
)
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new regression directory' }
    $out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
    $bin = (Resolve-Path 'build/windows/Release').Path
    $argsFrame = @{}
    $argsParticle = @{}
    if ($ReferenceDirectory) {
        $ref = (Resolve-Path $ReferenceDirectory).Path
        $argsFrame.ReferenceDirectory = "$ref/frames"
        $argsParticle.ReferenceImage = "$ref/particles/particles.png"
    }
    & "$bin/vulkcore_render_sample.exe" "$out/sample.png"
    if ($LASTEXITCODE) { throw 'Standalone render failed' }
    Add-Type -AssemblyName System.Drawing
    $sample = [Drawing.Bitmap]::FromFile("$out/sample.png")
    try {
        $pixel = $sample.GetPixel([int]($sample.Width / 2), [int]($sample.Height / 2))
        $background = $sample.GetPixel(5, 5)
        if ($pixel.G -le $background.G + 40 -or $pixel.B -le $pixel.R + 40) {
            throw 'Standalone frame does not contain the cyan rectangle'
        }
    } finally { $sample.Dispose() }
    ./scripts/renderer-regression.ps1 -OutputDirectory "$out/frames" -Benchmark:$Benchmark -Stages:$Stages @argsFrame
    ./scripts/frame-packet-regression.ps1 -FrameDirectory "$out/frames" -OutputDirectory "$out/particles" @argsParticle
    ./scripts/vulkan-regression.ps1 -OutputDirectory "$out/backend"
    foreach ($name in 'solid_to_wireframe', 'yasuo_high_noon_q3', 'game') {
        & "$bin/vulkcore_player_smoke.exe" "scenes/$name.scene" "$out/player/$name" > "$out/$name.log" 2> "$out/$name.err"
        if ($LASTEXITCODE) { throw "Player regression failed for $name" }
    }
    ./scripts/scene-regression.ps1 -OutputDirectory "$out/roundtrip"
} finally {
    Pop-Location
}
