param(
    [Parameter(Mandatory)][string] $OutputDirectory,
    [string] $ReferenceDirectory,
    [switch] $Benchmark,
    [switch] $Stages,
    [switch] $CompareOnly
)
$ErrorActionPreference = 'Stop'

function Read-FramePixels([string] $Path) {
    Add-Type -AssemblyName System.Drawing
    $image = [Drawing.Bitmap]::FromFile($Path)
    try {
        if ($image.Width -ne 1280 -or $image.Height -ne 720) { throw "Unexpected size in $Path" }
        $rect = [Drawing.Rectangle]::new(0, 0, 1280, 720)
        $bits = $image.LockBits($rect, [Drawing.Imaging.ImageLockMode]::ReadOnly,
                               [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        try {
            if ($bits.Stride -ne 5120) { throw "Unexpected stride in $Path" }
            $pixels = [int[]]::new(1280 * 720)
            [Runtime.InteropServices.Marshal]::Copy($bits.Scan0, $pixels, 0, $pixels.Length)
            return ,$pixels
        } finally { $image.UnlockBits($bits) }
    } finally { $image.Dispose() }
}

function Test-TerrainFrame([string] $Expected, [string] $Actual) {
    # Repeated renders of the same GPU-culled grass scene vary at a few pixels.
    $a = Read-FramePixels $Expected
    $b = Read-FramePixels $Actual
    $changed = 0
    $peak = 0
    for ($i = 0; $i -lt $a.Length; ++$i) {
        if ($a[$i] -eq $b[$i]) { continue }
        ++$changed
        foreach ($shift in 0, 8, 16, 24) {
            $delta = (($a[$i] -shr $shift) -band 255) - (($b[$i] -shr $shift) -band 255)
            $peak = [Math]::Max($peak, [Math]::Abs($delta))
        }
        if ($changed -gt 64 -or $peak -gt 32) { return $false }
    }
    Write-Host "game.png changed pixels=$changed, maximum channel difference=$peak"
    return $true
}

function Compare-Scene([string] $Name, [string] $Reference, [string] $Output) {
    foreach ($file in "$Name.png", "$Name.state") {
        $expected = Join-Path $Reference $file
        $actual = Join-Path $Output $file
        if ((Get-FileHash $expected).Hash -eq (Get-FileHash $actual).Hash) { continue }
        if ($file -eq 'game.png' -and (Test-TerrainFrame $expected $actual)) { continue }
        throw "Difference from reference in $file"
    }
}

Push-Location (Join-Path $PSScriptRoot '..')
try {
    if ($Stages) { $Benchmark = $true }
    if ($CompareOnly -and (!$ReferenceDirectory -or $Benchmark)) {
        throw 'CompareOnly requires a reference and cannot run a benchmark'
    }
    $out = if ($CompareOnly) { (Resolve-Path $OutputDirectory).Path }
           else { (New-Item -ItemType Directory -Force $OutputDirectory).FullName }
    if ($ReferenceDirectory) {
        $reference = (Resolve-Path $ReferenceDirectory).Path
        if ($reference -eq $out) { throw 'Use separate output and reference directories' }
    }
    foreach ($name in 'solid_to_wireframe', 'yasuo_high_noon_q3', 'game') {
        if ($CompareOnly) {
            Compare-Scene $name $reference $out
            continue
        }
        $scene = "scenes/$name.scene"
        $png = "$out/$name.png"
        & ./build/windows/Release/vulkcore.exe --scene $scene --capture-frame 0.5 1.0 1280 720 $png > "$out/$name.log" 2> "$out/$name.err"
        if ($LASTEXITCODE) { throw "Capture failed for $name. See $out/$name.err" }
        $summary = Get-Content "$out/$name.log" | Where-Object { $_ -match '^(Capture |Patrol |Terrain chunks queued:)' } | Sort-Object
        if (!($summary -match '^Capture ')) { throw "Missing capture diagnostics for $name" }
        $summary | Set-Content "$out/$name.state"
        Write-Output "$name $summary"
        if ($ReferenceDirectory) { Compare-Scene $name $reference $out }
        if ($Benchmark) {
            $arguments = @($scene)
            if ($Stages) { $arguments += '--stages' }
            $process = Start-Process ./build/windows/Release/vulkcore_renderer_baseline.exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$out/$name.perf" -RedirectStandardError "$out/$name.perf.err"
            $peak = 0
            while (!$process.WaitForExit(100)) {
                $process.Refresh()
                if (!$process.HasExited) { $peak = [Math]::Max([long]$peak, $process.PeakWorkingSet64) }
            }
            if ($process.ExitCode -ne 0) { throw "Benchmark failed for $name" }
            "PeakWorkingSetBytes=$peak" | Add-Content "$out/$name.perf"
            Get-Content "$out/$name.perf" | Where-Object { $_ -match '^(\w+P95(?:Ms|Bytes)|LoadMs|PeakWorkingSetBytes)=' }
        }
    }
} finally {
    Pop-Location
}
