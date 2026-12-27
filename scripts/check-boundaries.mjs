// Inspect the build MSBuild actually compiled, including indirect includes and
// project references. Missing compiler data is a failure, never an empty graph.
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

const root = fileURLToPath(new URL('../', import.meta.url));
const build = path.join(root, 'build/windows');
const config = process.argv[2] ?? 'Release';
const normalize = p => p.replaceAll('\\', '/').toLowerCase();
const base = normalize(root);
const words = s => s.split(' ').filter(Boolean);
const sdk = process.env.VULKAN_SDK && normalize(path.join(process.env.VULKAN_SDK, "include"));
const runtime = 'imgui physics placement render_data render_vk scene_data scene_io session simulation support terrain';
const allowed = {
    physics: '', placement: '', support: '', browser: '', scene_data: '', render_data: '',
    terrain: 'support', scene_io: 'placement scene_data',
    simulation: 'physics scene_data', session: 'physics scene_data simulation',
    export: 'placement scene_data scene_io', render_vk: 'render_data',
    render_sample: 'render_data render_vk support terrain',
    desktop_headers: runtime + ' runtime browser editor export',
    cpu_headers: '', editor: 'browser imgui physics scene_data session simulation',
    runtime: runtime + ' browser editor export', player_runtime: runtime,
};
const hosts = ['desktop_headers', 'editor', 'runtime', 'player_runtime'];
const gpu = ['render_vk', 'render_sample'];
const failures = new Set();

function forbidden(target, file) {
    const local = file.startsWith(base) ? file.slice(base.length) : file;
    if (target === 'player_runtime')
        return /\/(editor\/(?!editorsession\.hpp)|export\/)|\/(editorfiledialog|editortrash)\./.test(local);
    if (hosts.includes(target)) return false;
    if (/\/(imgui[^/]*\.h|imgui[^/]*\/|backends\/imgui)/.test(file)) return true;
    if (!gpu.includes(target) && /\/(vulkan|glfw)\//.test(file) &&
        !file.endsWith('/renderer/vulkan/submissiontracker.hpp')) return true;
    if (!file.startsWith(base) || target === 'cpu_headers') return false;
    const relative = local;
    if (relative.startsWith('src/'))
        return !gpu.includes(target) || !/^src\/renderer\/(vulkan\/|hdrcomposition\.hpp)/.test(relative);
    if (!relative.startsWith('include/vulkcore/')) return false;
    const header = relative.slice('include/vulkcore/'.length);
    if (/^(core|geometry|terrain)\//.test(header) || header === 'gameplay/playersettings.hpp') return false;
    if (/^renderer\/(mesh|particlesystem|frustum|uniformbuffer|sceneeffects|sceneprojection)\.hpp$/.test(header)) return false;
    if (header.startsWith('utils/')) {
        if (target === 'terrain') return !/^utils\/(fileutils|sbfresloader)\.hpp$/.test(header);
        return !(gpu.includes(target) || target === 'support') || !/^utils\/(fileutils|screenshot)\.hpp$/.test(header);
    }
    if (gpu.includes(target))
        return !/^(render|runtime|renderer\/vulkan)\//.test(header) &&
            !/^renderer\/(buffer|texture|swapchain|vulkancontext|surfacepresentation)\.hpp$/.test(header) &&
            !/^platform\/(window|windowinput|movementinput)\.hpp$/.test(header);
    if (target === 'render_data') return !header.startsWith('render/');
    if (target === 'browser') return header !== 'editor/browsermodel.hpp';
    if (header.startsWith('export/')) return target !== 'export';
    if (header.startsWith('physics/')) return !['physics', 'simulation'].includes(target);
    if (/^(gameplay|platform|simulation)\//.test(header))
        return !['simulation', 'session'].includes(target) || /^platform\/(?!movementinput|windowinput)/.test(header);
    if (header.startsWith('session/')) return target !== 'session';
    if (header === 'scene/sceneserializer.hpp') return !['scene_io', 'export'].includes(target);
    return !header.startsWith('scene/');
}

for (const [target, links] of Object.entries(allowed)) {
    const name = 'vulkcore_' + target;
    const project = fs.readFileSync(path.join(build, name + '.vcxproj'), 'utf8');
    if (!hosts.includes(target) && !gpu.includes(target)) {
        // Even an unused PUBLIC Vulkan::Headers or GLFW target propagates its search path.
        for (const [, dirs] of project.matchAll(/<AdditionalIncludeDirectories>(.*?)<\/AdditionalIncludeDirectories>/g)) {
            for (const entry of dirs.split(';')) {
                const folder = normalize(entry);
                if ((sdk && folder === sdk) || /\/(glfw(?:-src)?\/include|imgui(?:-src)?)$/.test(folder))
                    failures.add(name + ' -> include path ' + entry);
            }
        }
    }
    const checkLink = dep => {
        if (!words(links).includes(dep)) failures.add(name + ' -> vulkcore_' + dep);
    };
    for (const [, ref] of project.matchAll(/<ProjectReference Include="([^"]+)"/g)) {
        const dep = path.basename(ref, '.vcxproj').toLowerCase();
        if (dep === 'vulkcore') failures.add(name + ' -> VulkCore');
        if (dep.startsWith('vulkcore_')) checkLink(dep.slice(9));
    }
    for (const [, libs] of project.matchAll(/<AdditionalDependencies>(.*?)<\/AdditionalDependencies>/g)) {
        for (const lib of libs.split(';')) {
            const file = path.basename(lib).toLowerCase();
            if (!hosts.includes(target) && !gpu.includes(target) && /^(vulkan|glfw|imgui)/.test(file))
                failures.add(name + ' -> ' + file);
            if (file.startsWith('vulkcore_') && file.endsWith('.lib')) {
                const dep = file.slice(9, -4);
                checkLink(dep.endsWith('d') && !Object.hasOwn(allowed, dep) ? dep.slice(0,-1) : dep);
            }
        }
    }
    const sources = new Set([...project.matchAll(/<ClCompile Include="([^"]+\.cpp)"/gi)].map(m => normalize(m[1])));
    if (!sources.size) throw Error('No sources found in ' + name);
    const dir = path.join(build, name + '.dir', config);
    const seen = new Set();
    for (const log of fs.readdirSync(dir, {recursive: true}).filter(f => /cl\.read\.\d+\.tlog$/i.test(f))) {
        let unit;
        for (const line of fs.readFileSync(path.join(dir, log), 'utf16le').replace(/^\uFEFF/, '').split(/\r?\n/)) {
            if (line.startsWith('^')) {
                unit = normalize(line.slice(1));
                if (sources.has(unit)) seen.add(unit);
            } else if (line && sources.has(unit) && forbidden(target, normalize(line))) {
                failures.add(name + ' (' + path.basename(unit) + ') -> ' + line);
            }
        }
    }
    for (const unit of sources) if (!seen.has(unit)) failures.add('Missing compiler dependencies for ' + unit);
    console.log(name, seen.size + '/' + sources.size);
}
if (failures.size) {
    for (const problem of failures) console.error(problem);
    process.exitCode = 1;
}
