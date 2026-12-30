param(
    [Parameter(Mandatory)][string] $FrameDirectory,
    [Parameter(Mandatory)][string] $OutputDirectory,
    [string] $ReferenceImage
)
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $frames = (Resolve-Path $FrameDirectory).Path
    if (!(Select-String -Quiet -Path "$frames/game.log" -Pattern '^Frame patches=([1-9]|0 skinned=[1-9])')) {
        throw 'The game frame must include a dynamic vertex update'
    }
    $out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
    $scene = Get-Content scenes/solid_to_wireframe.scene -Raw
    $assets = (Resolve-Path assets).Path.Replace('\', '/')
    $scene = $scene.Replace('../assets/', "$assets/")
    # Fixed red emitter above the car, without lifetime, speed or direction randomness.
    $emitter = 'particle_system_object 9000001 1 1 1 300 10 3000 1 0 1 0 0.4 0.4 0 0 0 2 0 0 1 0 0 0 0 1 1 0 0 1 1 0 0 1'
    [IO.File]::WriteAllText("$out/particle.scene", "$scene`n$emitter`n")
    & ./build/windows/Release/vulkcore.exe --scene "$out/particle.scene" --capture-frame 0.5 1.0 1280 720 "$out/particles.png" > "$out/particles.log" 2> "$out/particles.err"
    if ($LASTEXITCODE -or !(Select-String -Quiet -Path "$out/particles.log" -Pattern '^Frame .* particles=1 ')) {
        throw "Expected one particle batch. See $out/particles.log and $out/particles.err"
    }
    $hash = (Get-FileHash "$out/particles.png").Hash
    if ($hash -eq (Get-FileHash "$frames/solid_to_wireframe.png").Hash) {
        throw 'Particle batch did not change the rendered image'
    }
    if ($ReferenceImage -and $hash -ne (Get-FileHash $ReferenceImage).Hash) {
        throw 'Particle image differs from the reference'
    }
    Write-Output "Dynamic vertices and particle batch passed. SHA256 $hash"
} finally {
    Pop-Location
}
