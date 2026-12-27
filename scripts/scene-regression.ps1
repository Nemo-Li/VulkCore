param([Parameter(Mandatory)][string] $OutputDirectory)
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new regression directory' }
    $out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
    $bin = (Resolve-Path 'build/windows/Release').Path
    $original = Get-FileHash scenes/*.scene, scenes/*.placements.yml
    foreach ($name in 'solid_to_wireframe', 'yasuo_high_noon_q3', 'game') {
        $scene = "scenes/$name.scene"
        & "$bin/vulkcore_scene_runtime_smoke.exe" $scene "$out/$name" > "$out/$name.log" 2> "$out/$name.err"
        if ($LASTEXITCODE) { throw "Save or reopen failed. See $out/$name.err" }
        $state = Get-Content "$out/$name.log" | Where-Object { $_ -match '^Capture ' }
        if ($state -notmatch 'warnings=0$' -or !$state) { throw "Unexpected scene state for $name" }
        Write-Output "$name $state"
        $saved = "$out/$name/$name.scene"
        $project = "$out/ohos-$name"
        & "$bin/vulkcore.exe" --scene $saved --export-ohos $project
        if ($LASTEXITCODE) { throw "Export failed for $name" }
        $payload = "$project/entry/src/main/resources/rawfile/vulkcore"
        if ((Get-Content "$payload/startup.txt" -Raw).Trim() -ne "scenes/$name.scene") {
            throw "Incorrect startup scene for $name"
        }
        foreach ($file in 'src/Scene/SceneReader.cpp','src/Scene/SceneWriter.cpp',
                           'src/Scene/SceneDocument.cpp','src/Scene/SceneReferences.cpp',
                           'include/vulkcore/Scene/SceneSerializer.hpp','include/vulkcore/Gameplay/PlayerSettings.hpp',
                           'src/Renderer/Vulkan/MaterialBindings.cpp','src/Renderer/ParticleSystem.cpp',
                           'src/Simulation/TransformSystem.cpp','src/Simulation/AnimationSystem.cpp',
                           'include/vulkcore/Simulation/SimulationWorld.hpp','src/Session/SceneSession.cpp',
                           'include/vulkcore/Render/FramePlan.hpp','include/vulkcore/Renderer/Vulkan/SubmissionTracker.hpp',
                           'include/vulkcore/Renderer/Vulkan/VulkanRenderer.hpp',
                           'src/Renderer/Vulkan/FrameScheduler.cpp','src/Renderer/Vulkan/MeshUploader.cpp',
                           'src/Renderer/Vulkan/TargetSet.cpp','src/Renderer/Vulkan/DrawPasses.cpp',
                           'src/Renderer/Vulkan/EffectPasses.cpp','src/Renderer/Vulkan/VulkanRenderer.cpp',
                           'src/Render/RenderExtract.cpp','src/Renderer/RendererFrameAdapter.cpp',
                           'src/Platform/WindowBindings.cpp','include/vulkcore/Platform/WindowBindings.hpp',
                           'include/vulkcore/Runtime/FrameCoordinator.hpp','include/vulkcore/Render/RenderPacket.hpp',
                           'include/vulkcore/Render/RenderExtract.hpp','include/vulkcore/Session/SceneSession.hpp','include/vulkcore/Editor/EditorSession.hpp','CMakeLists.txt') {
            if ((Get-FileHash "$project/engine/$file").Hash -ne (Get-FileHash $file).Hash) {
                throw "Exported source mismatch for $file"
            }
        }
        & "$bin/vulkcore_scene_io_smoke.exe" "$payload/scenes/$name.scene"
        if ($LASTEXITCODE) { throw "Invalid exported resources for $name" }
        $files = Get-ChildItem $payload -Recurse -File |
            ForEach-Object { [IO.Path]::GetRelativePath($payload, $_.FullName).Replace('\', '/') }
        $files = $files | Where-Object { $_ -ne 'manifest.txt' }
        if (Compare-Object (Get-Content "$payload/manifest.txt") $files -CaseSensitive) {
            throw "Incorrect manifest for $name"
        }
        # Resolve legacy paths against the package, not the development checkout.
        Push-Location $payload
        try {
            & "$bin/vulkcore.exe" --scene "scenes/$name.scene" --capture-frame 0.5 1.0 1280 720 "$out/$name-exported.png" > "$out/$name-exported.log" 2> "$out/$name-exported.err"
            if ($LASTEXITCODE) { throw "Cannot open packaged $name" }
            $packaged = Get-Content "$out/$name-exported.log" | Where-Object { $_ -match '^Capture ' }
            if ($packaged -ne $state) { throw "Packaged scene differs: $packaged" }
        } finally {
            Pop-Location
        }
    }
    foreach ($file in $original) {
        if ((Get-FileHash $file.Path).Hash -ne $file.Hash) { throw "Source modified: $($file.Path)" }
    }
} finally {
    Pop-Location
}
