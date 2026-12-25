#!/usr/bin/env python3
"""
Export Howl's Moving Castle from Blender (.blend) to a game-ready glTF Binary (.glb)
for VulkCore.

Usage:
  /Applications/Blender.app/Contents/MacOS/Blender -b \
    "/Users/nemo/Downloads/howls-moving-castle-views/Blender/Castle - Motion.blend" \
    --python /Users/nemo/Study/VulkCore/scripts/export_howls_castle.py
"""

import json
import os
import shutil
import struct
import sys
import tempfile
import bpy
import numpy as np
from mathutils import Matrix, Vector


DEFAULT_OUTPUT = "/Users/nemo/Study/VulkCore/assets/models/local/howls_moving_castle/howls_moving_castle.glb"
TEX_SIZE = 512

# Per-texture Sobel normal-map relief scale (calibrated to original Bump Distance/Strength)
NORMAL_SCALE_BY_PREFIX = {
    "Foundry": 6.5,
    "Larch": 3.8,
    "Weather": 4.5,
}
NORMAL_MAP_STRENGTH = 0.65


def parse_output_path():
    argv = sys.argv
    if "--" in argv:
        extra = argv[argv.index("--") + 1 :]
        if extra:
            return os.path.abspath(extra[0])
    return DEFAULT_OUTPUT


def linear_to_srgb(arr: np.ndarray) -> np.ndarray:
    """Exact IEC 61966-2-1 linear RGB -> sRGB conversion."""
    x = np.clip(arr, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def downsample_box(arr: np.ndarray, target_size: int) -> np.ndarray:
    """Exact anti-aliased block-mean downsampling when source size is an integer multiple."""
    h, w, c = arr.shape
    if h == target_size and w == target_size:
        return arr.copy()
    if h % target_size == 0 and w % target_size == 0:
        fy = h // target_size
        fx = w // target_size
        return arr.reshape(target_size, fy, target_size, fx, c).mean(axis=(1, 3))
    # Fallback bilinear sampling
    ys = np.linspace(0, h - 1, target_size)
    xs = np.linspace(0, w - 1, target_size)
    y0 = np.floor(ys).astype(np.int32)
    x0 = np.floor(xs).astype(np.int32)
    y1 = np.minimum(y0 + 1, h - 1)
    x1 = np.minimum(x0 + 1, w - 1)
    wy = (ys - y0)[:, None, None]
    wx = (xs - x0)[None, :, None]
    out = (
        arr[y0[:, None], x0[None, :]] * (1 - wy) * (1 - wx)
        + arr[y0[:, None], x1[None, :]] * (1 - wy) * wx
        + arr[y1[:, None], x0[None, :]] * wy * (1 - wx)
        + arr[y1[:, None], x1[None, :]] * wy * wx
    )
    return out.astype(np.float32)


def compute_normal_map(height: np.ndarray, scale: float) -> np.ndarray:
    """
    Generate seamless periodic OpenGL (+Y) tangent-space normal map from a 2D height field.
    Note: Blender image rows run bottom (v=0, row=0) to top (v=1, row=H-1),
    so +v is +row (+Y in OpenGL tangent space).
    """
    # Sobel X (+u = +col): right - left
    gx = (
        -np.roll(np.roll(height, 1, axis=0), 1, axis=1)
        + np.roll(np.roll(height, 1, axis=0), -1, axis=1)
        - 2.0 * np.roll(height, 1, axis=1)
        + 2.0 * np.roll(height, -1, axis=1)
        - np.roll(np.roll(height, -1, axis=0), 1, axis=1)
        + np.roll(np.roll(height, -1, axis=0), -1, axis=1)
    ) / 8.0

    # Sobel Y (+v = +row): top (row+1, roll -1) - bottom (row-1, roll +1)
    gy = (
        -np.roll(np.roll(height, 1, axis=0), 1, axis=1)
        - 2.0 * np.roll(height, 1, axis=0)
        - np.roll(np.roll(height, 1, axis=0), -1, axis=1)
        + np.roll(np.roll(height, -1, axis=0), 1, axis=1)
        + 2.0 * np.roll(height, -1, axis=0)
        + np.roll(np.roll(height, -1, axis=0), -1, axis=1)
    ) / 8.0

    nx = -gx * scale
    ny = -gy * scale
    nz = np.ones_like(height, dtype=np.float32)
    inv_len = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
    nx *= inv_len
    ny *= inv_len
    nz *= inv_len

    rgba = np.empty((height.shape[0], height.shape[1], 4), dtype=np.float32)
    rgba[:, :, 0] = np.clip(nx * 0.5 + 0.5, 0.0, 1.0)
    rgba[:, :, 1] = np.clip(ny * 0.5 + 0.5, 0.0, 1.0)
    rgba[:, :, 2] = np.clip(nz * 0.5 + 0.5, 0.0, 1.0)
    rgba[:, :, 3] = 1.0
    return rgba


def save_blender_png(name: str, rgba: np.ndarray, out_path: str, colorspace: str) -> bpy.types.Image:
    """Create a Blender image from float32 (H,W,4) values in [0,1], save PNG, and reload cleanly."""
    h, w, _ = rgba.shape
    img = bpy.data.images.new(name=name, width=w, height=h, alpha=False)
    img.colorspace_settings.name = colorspace
    img.pixels.foreach_set(np.ascontiguousarray(rgba, dtype=np.float32).ravel())
    img.filepath_raw = out_path
    img.file_format = "PNG"
    img.save()
    # Reload from disk and pack so glTF exporter embeds the exact PNG bytes
    bpy.data.images.remove(img)
    loaded = bpy.data.images.load(out_path)
    loaded.name = name
    loaded.colorspace_settings.name = colorspace
    loaded.pack()
    return loaded


def get_collection_objects_recursive(col):
    objs = set(col.objects)
    for child in col.children:
        objs.update(get_collection_objects_recursive(child))
    return objs


def find_collection(substr: str):
    for col in bpy.data.collections:
        if substr in col.name:
            return col
    raise RuntimeError(f"Collection containing {substr!r} not found")


def find_action(substr: str):
    for act in bpy.data.actions:
        if substr in act.name:
            return act
    raise RuntimeError(f"Action containing {substr!r} not found")


def count_mesh_tris(me) -> int:
    return sum(len(p.vertices) - 2 for p in me.polygons)


def decimate_ratio_for_mesh(tris: int, is_locomotion: bool) -> float:
    """
    Careful tiered decimation to bring raw 776k tris (no bevel) into ~160k-190k tris
    while leaving Locomotion (legs/talons) and small detail meshes 100% untouched.
    """
    if is_locomotion:
        return 1.0
    if tris >= 20000:
        return 0.14
    if tris >= 10000:
        return 0.18
    if tris >= 5000:
        return 0.22
    if tris >= 2000:
        return 0.30
    if tris >= 1000:
        return 0.45
    return 1.0


def filter_scene():
    castle_col = find_collection("Castle")
    rig_col = find_collection("Rig")
    loc_col = find_collection("Locomotion")

    keep_objs = get_collection_objects_recursive(castle_col) | get_collection_objects_recursive(rig_col)
    castle_meshes = sorted([o for o in get_collection_objects_recursive(castle_col) if o.type == "MESH"], key=lambda o: o.name)
    armatures = [o for o in get_collection_objects_recursive(rig_col) if o.type == "ARMATURE"]
    if len(armatures) != 1:
        raise RuntimeError(f"Expected 1 armature in Rig collection, found {len(armatures)}")
    arm = armatures[0]
    loc_mesh_names = {o.name for o in get_collection_objects_recursive(loc_col) if o.type == "MESH"}

    # Remove all non-castle / non-rig objects
    removed_objs = 0
    for obj in list(bpy.data.objects):
        if obj not in keep_objs:
            bpy.data.objects.remove(obj, do_unlink=True)
            removed_objs += 1

    # Remove excluded top-level collections (Museum light, Tracking stage, Steam, etc.)
    keep_cols = {castle_col, rig_col}
    def collect_children(col):
        for c in col.children:
            keep_cols.add(c)
            collect_children(c)
    collect_children(castle_col)
    collect_children(rig_col)

    removed_cols = 0
    for col in list(bpy.data.collections):
        if col not in keep_cols:
            bpy.data.collections.remove(col)
            removed_cols += 1

    print(f"[Export] Filtered scene: kept {len(castle_meshes)} castle meshes + 1 armature ({arm.name!r}); removed {removed_objs} objects, {removed_cols} collections.")
    return arm, castle_meshes, loc_mesh_names


def sample_reference_world_positions(arm, walk_act, body_obj_name, foot_obj_name, frames=(1, 15, 30, 45, 60)):
    """Sample world-space vertex 0 of a body mesh and a foot mesh before conversion for exact fidelity checks."""
    arm.data.pose_position = "POSE"
    if not arm.animation_data:
        arm.animation_data_create()
    arm.animation_data.action = walk_act
    samples = {}
    body_obj = bpy.data.objects[body_obj_name]
    foot_obj = bpy.data.objects[foot_obj_name]
    for f in frames:
        bpy.context.scene.frame_set(f)
        dg = bpy.context.evaluated_depsgraph_get()
        eb = body_obj.evaluated_get(dg)
        mb = eb.to_mesh()
        b_pos = (eb.matrix_world @ mb.vertices[0].co).copy()
        eb.to_mesh_clear()

        ef = foot_obj.evaluated_get(dg)
        mf = ef.to_mesh()
        f_pos = (ef.matrix_world @ mf.vertices[0].co).copy()
        ef.to_mesh_clear()
        samples[f] = (b_pos, f_pos)
    return samples


def remove_bevel_modifiers(castle_meshes):
    removed = 0
    for obj in castle_meshes:
        for mod in list(obj.modifiers):
            if mod.type == "BEVEL":
                obj.modifiers.remove(mod)
                removed += 1
    total_tris = sum(count_mesh_tris(o.data) for o in castle_meshes)
    print(f"[Export] Removed {removed} BEVEL modifiers. Remaining raw tris: {total_tris:,}")
    return total_tris


def extract_seam_wash_materials(castle_meshes):
    """Return mapping mat_name -> wash_color RGB (linear float32) for materials using Attribute('Seam wash')."""
    wash_by_mat = {}
    all_mats = {s.material for o in castle_meshes for s in o.material_slots if s.material}
    for m in all_mats:
        if not m.use_nodes:
            continue
        for node in m.node_tree.nodes:
            if node.type == "MIX_RGB" and node.inputs["Fac"].is_linked:
                src = node.inputs["Fac"].links[0].from_node
                if src.type == "ATTRIBUTE" and src.attribute_name == "Seam wash":
                    c2 = tuple(float(x) for x in node.inputs["Color2"].default_value[:3])
                    wash_by_mat[m.name] = c2
                    break
    return wash_by_mat


def bake_seam_wash_to_color0(castle_meshes, wash_by_mat):
    """
    Bake custom CORNER FLOAT 'Seam wash' into glTF-exportable CORNER BYTE_COLOR 'Color'
    using exact linear shader multiply curve: 1.0 - fac * (1.0 - wash_color).
    """
    baked_count = 0
    for obj in castle_meshes:
        me = obj.data
        if "Seam wash" not in me.attributes:
            continue
        sw_attr = me.attributes["Seam wash"]
        n_loops = len(me.loops)
        sw_vals = np.empty(n_loops, dtype=np.float32)
        sw_attr.data.foreach_get("value", sw_vals)
        sw_vals = np.clip(sw_vals, 0.0, 1.0)

        # Build per-loop linear RGBA (default pure white for faces whose material doesn't use Seam wash)
        rgba = np.ones((n_loops, 4), dtype=np.float32)
        slot_mats = [s.material.name if s.material else None for s in obj.material_slots]
        for poly in me.polygons:
            mname = slot_mats[poly.material_index] if poly.material_index < len(slot_mats) else None
            wc = wash_by_mat.get(mname)
            if wc is None:
                continue
            ls = poly.loop_start
            le = ls + poly.loop_total
            f = sw_vals[ls:le]
            rgba[ls:le, 0] = 1.0 - f * (1.0 - wc[0])
            rgba[ls:le, 1] = 1.0 - f * (1.0 - wc[1])
            rgba[ls:le, 2] = 1.0 - f * (1.0 - wc[2])

        # Remove any existing color attributes, create clean BYTE_COLOR CORNER 'Color'
        for ca in list(me.color_attributes):
            me.color_attributes.remove(ca)
        col_attr = me.color_attributes.new(name="Color", type="BYTE_COLOR", domain="CORNER")
        col_attr.data.foreach_set("color", rgba.ravel())

        # Remove original custom FLOAT attribute so it won't confuse anything
        me.attributes.remove(sw_attr)
        baked_count += 1

    print(f"[Export] Baked 'Seam wash' into linear COLOR_0 ('Color') on {baked_count} meshes.")


def convert_all_to_armature_skinning(arm, castle_meshes):
    """
    Convert all BONE-parented meshes to ARMATURE-skinned meshes and bake world-space
    rest transforms directly into mesh geometry so every skinned mesh shares identity
    local transform with the Armature (bulletproof in Blender + Assimp/VulkCore).
    """
    # Force REST pose and zero all pose bones before capturing world rest transforms
    arm.data.pose_position = "REST"
    saved_action = arm.animation_data.action if arm.animation_data else None
    if arm.animation_data:
        arm.animation_data.action = None
    for pb in arm.pose.bones:
        pb.location = (0.0, 0.0, 0.0)
        pb.rotation_quaternion = (1.0, 0.0, 0.0, 0.0)
        pb.rotation_euler = (0.0, 0.0, 0.0)
        pb.scale = (1.0, 1.0, 1.0)
    bpy.context.view_layer.update()

    arm_inv = arm.matrix_world.inverted()
    converted_bone_count = 0
    baked_xform_count = 0

    for obj in castle_meshes:
        if obj.data.users > 1:
            obj.data = obj.data.copy()

        # Normalize UV layer name to 'UVMap' so joining never creates duplicate TEXCOORD layers
        if len(obj.data.uv_layers) > 0:
            obj.data.uv_layers[0].name = "UVMap"

        was_bone_parented = (obj.parent == arm and obj.parent_type == "BONE" and bool(obj.parent_bone))
        parent_bone_name = obj.parent_bone if was_bone_parented else None

        # Capture exact rest-pose transform relative to Armature
        mw = obj.matrix_world.copy()
        local_to_arm = arm_inv @ mw

        # Bake transform into mesh vertices
        if any(abs(local_to_arm[i][j] - (1.0 if i == j else 0.0)) > 1e-6 for i in range(4) for j in range(4)):
            obj.data.transform(local_to_arm)
            if local_to_arm.determinant() < 0.0:
                obj.data.flip_normals()
            baked_xform_count += 1

        # Re-parent cleanly as OBJECT child of Armature with identity local matrix
        obj.parent = arm
        obj.parent_type = "OBJECT"
        obj.parent_bone = ""
        obj.matrix_parent_inverse = Matrix.Identity(4)
        obj.matrix_basis = Matrix.Identity(4)

        if was_bone_parented:
            vg = obj.vertex_groups.get(parent_bone_name)
            if vg is None:
                vg = obj.vertex_groups.new(name=parent_bone_name)
            all_verts = list(range(len(obj.data.vertices)))
            if all_verts:
                vg.add(all_verts, 1.0, "REPLACE")
            arm_mod = next((m for m in obj.modifiers if m.type == "ARMATURE"), None)
            if arm_mod is None:
                arm_mod = obj.modifiers.new(name="Armature", type="ARMATURE")
            arm_mod.object = arm
            arm_mod.use_vertex_groups = True
            converted_bone_count += 1

    bpy.context.view_layer.update()

    # Verify every castle mesh has ARMATURE modifier and every vertex has weight > 0
    unweighted_verts = 0
    for obj in castle_meshes:
        if not any(m.type == "ARMATURE" and m.object == arm for m in obj.modifiers):
            raise RuntimeError(f"Mesh {obj.name!r} is missing ARMATURE modifier after conversion!")
        for v in obj.data.vertices:
            if sum(g.weight for g in v.groups) <= 1e-6:
                unweighted_verts += 1

    if unweighted_verts > 0:
        raise RuntimeError(f"Found {unweighted_verts} unweighted vertices after skinning conversion!")

    # Restore action (will be cleaned up later)
    if arm.animation_data:
        arm.animation_data.action = saved_action
    arm.data.pose_position = "POSE"
    bpy.context.view_layer.update()

    print(f"[Export] Converted {converted_bone_count} BONE-parented meshes to ARMATURE skinning; baked rest transforms on {baked_xform_count} meshes; 0 unweighted vertices.")


def ensure_object_mode(active_obj=None):
    """Ensure every kept collection/object is visible and scene is in OBJECT mode."""
    def unhide_layer_col(lc):
        lc.exclude = False
        lc.hide_viewport = False
        for c in lc.children:
            unhide_layer_col(c)
    unhide_layer_col(bpy.context.view_layer.layer_collection)
    for o in bpy.context.scene.objects:
        o.hide_viewport = False
        o.hide_set(False)
    if active_obj is not None:
        bpy.context.view_layer.objects.active = active_obj
    if bpy.context.view_layer.objects.active and bpy.context.mode != "OBJECT":
        bpy.ops.object.mode_set(mode="OBJECT")


def deselect_all_objects():
    for o in bpy.context.scene.objects:
        if o.select_get():
            o.select_set(False)


def apply_tiered_decimation(arm, castle_meshes, loc_mesh_names):
    """Apply UV- & Material-delimited COLLAPSE decimation to high-poly non-Locomotion meshes."""
    ensure_object_mode(castle_meshes[0])
    arm.data.pose_position = "REST"
    bpy.context.view_layer.update()

    deselect_all_objects()
    decimated_meshes = 0
    before_tris = 0
    after_tris = 0
    fixed_unweighted = 0

    for obj in castle_meshes:
        tris = count_mesh_tris(obj.data)
        before_tris += tris
        is_loc = obj.name in loc_mesh_names
        ratio = decimate_ratio_for_mesh(tris, is_loc)
        if ratio >= 0.999:
            after_tris += tris
            continue

        # Remember dominant vertex group in case collapse creates any zero-weight vertex
        fallback_vg_name = obj.vertex_groups[0].name if len(obj.vertex_groups) > 0 else "Body"

        # Add DECIMATE modifier and move to top (before ARMATURE)
        dec = obj.modifiers.new(name="__DecimateExport", type="DECIMATE")
        dec.decimate_type = "COLLAPSE"
        dec.ratio = ratio
        dec.use_collapse_triangulate = False
        dec.delimit = {"MATERIAL", "UV"}

        bpy.context.view_layer.objects.active = obj
        obj.select_set(True)
        # Move decimate modifier to index 0 so it applies to rest mesh before ARMATURE
        while obj.modifiers.find(dec.name) > 0:
            bpy.ops.object.modifier_move_up(modifier=dec.name)
        bpy.ops.object.modifier_apply(modifier=dec.name)
        obj.select_set(False)

        # Verify no vertex lost bone weights during decimation
        fallback_vg = obj.vertex_groups.get(fallback_vg_name) or obj.vertex_groups.new(name=fallback_vg_name)
        zero_verts = [v.index for v in obj.data.vertices if sum(g.weight for g in v.groups) <= 1e-6]
        if zero_verts:
            fallback_vg.add(zero_verts, 1.0, "REPLACE")
            fixed_unweighted += len(zero_verts)

        new_tris = count_mesh_tris(obj.data)
        after_tris += new_tris
        decimated_meshes += 1

    arm.data.pose_position = "POSE"
    bpy.context.view_layer.update()
    print(f"[Export] Decimated {decimated_meshes} meshes: {before_tris:,} -> {after_tris:,} tris (Locomotion 100% untouched; repaired {fixed_unweighted} zero-weight verts).")
    return after_tris


def join_mesh_group(name: str, objs: list, arm):
    """Join a list of identically-parented skinned meshes into one clean mesh."""
    if not objs:
        return None
    # If ANY mesh in this group has 'Color' (from Seam wash), ensure ALL meshes in the group
    # have 'Color' initialized to pure white (1,1,1,1) before joining so Blender won't zero-fill!
    group_has_color = any("Color" in o.data.color_attributes for o in objs)
    if group_has_color:
        for o in objs:
            me = o.data
            if "Color" not in me.color_attributes:
                ca = me.color_attributes.new(name="Color", type="BYTE_COLOR", domain="CORNER")
                ones = np.ones(len(me.loops) * 4, dtype=np.float32)
                ca.data.foreach_set("color", ones)

    deselect_all_objects()
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.object.join()

    joined = bpy.context.view_layer.objects.active
    joined.name = name
    joined.data.name = name
    # Ensure exactly one ARMATURE modifier pointing to arm
    arm_mods = [m for m in joined.modifiers if m.type == "ARMATURE"]
    for extra in arm_mods[1:]:
        joined.modifiers.remove(extra)
    if not arm_mods:
        m = joined.modifiers.new(name="Armature", type="ARMATURE")
        m.object = arm
        m.use_vertex_groups = True
    else:
        arm_mods[0].object = arm
        arm_mods[0].use_vertex_groups = True
    return joined


def join_castle_meshes(arm, castle_meshes, loc_mesh_names, orig_body_mesh_names):
    """
    Join 127 meshes into 3 logical skinned meshes to slash draw calls from ~1,020 to ~105:
      - Castle_Body: 95 rigid Body-skinned meshes
      - Castle_Locomotion: 19 articulated leg/talon meshes
      - Castle_Animated: 13 animated funnels/rudders/gauges/trumpets/pennant meshes
    """
    arm.data.pose_position = "REST"
    bpy.context.view_layer.update()

    body_objs = [o for o in castle_meshes if o.name in orig_body_mesh_names]
    loc_objs = [o for o in castle_meshes if o.name in loc_mesh_names and o.name not in orig_body_mesh_names]
    anim_objs = [o for o in castle_meshes if o.name not in orig_body_mesh_names and o.name not in loc_mesh_names]

    joined_objs = []
    for gname, gobjs in [
        ("Castle_Body", body_objs),
        ("Castle_Locomotion", loc_objs),
        ("Castle_Animated", anim_objs),
    ]:
        if gobjs:
            j = join_mesh_group(gname, gobjs, arm)
            joined_objs.append(j)
            print(f"[Export] Joined {len(gobjs):2d} meshes -> {gname:18s}: {len(j.data.vertices):6,d} verts, {count_mesh_tris(j.data):6,d} tris, {len(j.material_slots):2d} mats, has_color={'Color' in j.data.color_attributes}")

    arm.data.pose_position = "POSE"
    bpy.context.view_layer.update()
    return joined_objs


def rebuild_materials_and_textures(joined_objs, tmp_dir):
    """
    Synthesize 512x512 sRGB Base Color PNGs for all 58 channel-packed materials
    and 3 shared 512x512 tangent-space Normal map PNGs (Foundry, Larch, Weather).
    Preserve exact Metallic, effective average Roughness, and all 16 constant/emissive materials.
    """
    used_mats = sorted({s.material for o in joined_objs for s in o.material_slots if s.material}, key=lambda m: m.name)

    # Extract & downsample the 3 packed source images to 512x512
    source_maps_512 = {}
    normal_imgs = {}
    source_img_names_to_remove = []

    for img in list(bpy.data.images):
        matched_prefix = next((p for p in NORMAL_SCALE_BY_PREFIX if img.name.startswith(p)), None)
        if matched_prefix is None:
            continue
        w, h = img.size
        px = np.empty(w * h * 4, dtype=np.float32)
        img.pixels.foreach_get(px)
        px = px.reshape((h, w, 4))
        px512 = downsample_box(px, TEX_SIZE)
        source_maps_512[img.name] = (matched_prefix, px512)
        source_img_names_to_remove.append(img.name)

        # Generate shared tangent-space normal map from B (relief) channel
        norm_rgba = compute_normal_map(px512[:, :, 2], NORMAL_SCALE_BY_PREFIX[matched_prefix])
        norm_path = os.path.join(tmp_dir, f"Normal_{matched_prefix}.png")
        normal_imgs[img.name] = save_blender_png(f"Normal_{matched_prefix}", norm_rgba, norm_path, "Non-Color")

    tex_mat_count = 0
    const_mat_count = 0

    for mat in used_mats:
        if not mat.use_nodes:
            const_mat_count += 1
            continue
        nt = mat.node_tree
        tex_nodes = [n for n in nt.nodes if n.type == "TEX_IMAGE" and n.image and n.image.name in source_maps_512]
        if not tex_nodes:
            # Constant Principled BSDF material (including emissive lamp/amber/reflection/glass/indigo)
            const_mat_count += 1
            continue

        src_img_name = tex_nodes[0].image.name
        prefix, px512 = source_maps_512[src_img_name]
        R = px512[:, :, 0]
        G = px512[:, :, 1]
        B = px512[:, :, 2]

        bsdf = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")
        vm = next(n for n in nt.nodes if n.type == "VECT_MATH")
        v_scale = float(vm.inputs[3].default_value)
        mix_ox = vm.inputs[0].links[0].from_node
        mix_pig = mix_ox.inputs["Color1"].links[0].from_node
        math_g = mix_ox.inputs["Fac"].links[0].from_node
        math_rgh = bsdf.inputs["Roughness"].links[0].from_node

        fac0 = float(mix_pig.inputs["Fac"].default_value)
        c1 = np.array(mix_pig.inputs["Color1"].default_value[:3], dtype=np.float32)
        c2 = np.array(mix_ox.inputs["Color2"].default_value[:3], dtype=np.float32)
        g_scale = float(math_g.inputs[1].default_value)
        rmul = float(math_rgh.inputs[1].default_value)
        radd = float(math_rgh.inputs[2].default_value)

        metallic = float(bsdf.inputs["Metallic"].default_value)
        specular = float(bsdf.inputs["Specular"].default_value)
        emission = tuple(float(x) for x in bsdf.inputs["Emission"].default_value[:4])
        emission_strength = float(bsdf.inputs["Emission Strength"].default_value)
        alpha = float(bsdf.inputs["Alpha"].default_value)

        # Exact Blender linear shader math:
        # 1. Mix(MULTIPLY, fac=fac0, Color1=c1, Color2=R)
        c1_rgb = c1[None, None, :]
        m1 = c1_rgb * (1.0 - fac0) + (c1_rgb * R[:, :, None]) * fac0
        # 2. Mix(MIX, fac=clamp(G * g_scale, 0, 1), Color1=m1, Color2=c2)
        fac2 = np.clip(G * g_scale, 0.0, 1.0)[:, :, None]
        m2 = m1 * (1.0 - fac2) + c2[None, None, :] * fac2
        # 3. VectorMath(SCALE, Scale=v_scale)
        base_linear = np.clip(m2 * v_scale, 0.0, 1.0)
        # 4. Linear -> sRGB for 8-bit PNG Base Color texture
        base_srgb = linear_to_srgb(base_linear)

        rgba = np.empty((TEX_SIZE, TEX_SIZE, 4), dtype=np.float32)
        rgba[:, :, :3] = base_srgb
        rgba[:, :, 3] = 1.0

        safe_name = "".join(ch if ch.isalnum() or ch in ("_", "-") else "_" for ch in mat.name)
        bc_path = os.path.join(tmp_dir, f"BaseColor_{safe_name}.png")
        bc_img = save_blender_png(f"BaseColor_{safe_name}", rgba, bc_path, "sRGB")

        # Effective average roughness
        eff_roughness = float(np.clip(B * rmul + radd, 0.0, 1.0).mean())

        # Rebuild clean glTF-native Principled BSDF node graph
        nt.nodes.clear()
        out_node = nt.nodes.new("ShaderNodeOutputMaterial")
        out_node.location = (400, 0)

        new_bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
        new_bsdf.location = (100, 0)
        new_bsdf.inputs["Metallic"].default_value = metallic
        new_bsdf.inputs["Roughness"].default_value = eff_roughness
        new_bsdf.inputs["Specular"].default_value = specular
        new_bsdf.inputs["Emission"].default_value = emission
        new_bsdf.inputs["Emission Strength"].default_value = emission_strength
        new_bsdf.inputs["Alpha"].default_value = alpha

        bc_node = nt.nodes.new("ShaderNodeTexImage")
        bc_node.location = (-260, 160)
        bc_node.image = bc_img

        norm_tex = nt.nodes.new("ShaderNodeTexImage")
        norm_tex.location = (-440, -140)
        norm_tex.image = normal_imgs[src_img_name]

        norm_map = nt.nodes.new("ShaderNodeNormalMap")
        norm_map.location = (-160, -140)
        norm_map.space = "TANGENT"
        norm_map.inputs["Strength"].default_value = NORMAL_MAP_STRENGTH

        nt.links.new(bc_node.outputs["Color"], new_bsdf.inputs["Base Color"])
        nt.links.new(norm_tex.outputs["Color"], norm_map.inputs["Color"])
        nt.links.new(norm_map.outputs["Normal"], new_bsdf.inputs["Normal"])
        nt.links.new(new_bsdf.outputs["BSDF"], out_node.inputs["Surface"])

        tex_mat_count += 1

    # Remove unused original packed source images & unused materials
    for img_name in source_img_names_to_remove:
        img = bpy.data.images.get(img_name)
        if img:
            bpy.data.images.remove(img)

    used_mat_set = set(used_mats)
    for m in list(bpy.data.materials):
        if m not in used_mat_set:
            bpy.data.materials.remove(m)

    print(f"[Export] Rebuilt {tex_mat_count} textured materials (512x512 sRGB BaseColor + 3 shared 512x512 tangent Normal maps); preserved {const_mat_count} constant/emissive materials.")


def prepare_animations(arm):
    """Keep ONLY Walk (1..61 = 2.50s seamless loop) and Idle (1..97 = 4.00s seamless loop)."""
    walk_act = find_action("Walk")
    idle_act = find_action("Idle")

    walk_act.name = "Walk"
    idle_act.name = "Idle"

    # Use inclusive seamless wrap frames (f61 == f1 -> 60/24 = 2.50s; f97 == f1 -> 96/24 = 4.00s)
    walk_act.use_frame_range = True
    walk_act.frame_start = 1.0
    walk_act.frame_end = 61.0

    idle_act.use_frame_range = True
    idle_act.frame_start = 1.0
    idle_act.frame_end = 97.0

    # Clear NLA tracks and remove all other actions
    if not arm.animation_data:
        arm.animation_data_create()
    for track in list(arm.animation_data.nla_tracks):
        arm.animation_data.nla_tracks.remove(track)
    arm.animation_data.action = walk_act

    removed_acts = 0
    for act in list(bpy.data.actions):
        if act not in (walk_act, idle_act):
            bpy.data.actions.remove(act)
            removed_acts += 1

    bpy.context.scene.frame_start = 1
    bpy.context.scene.frame_end = 61
    bpy.context.scene.frame_set(1)
    print(f"[Export] Kept 2 actions: Walk (1..61, 2.50s) & Idle (1..97, 4.00s); removed {removed_acts} other actions.")
    return walk_act, idle_act


def ensure_walk_is_clip_zero(glb_path: str):
    """
    Guarantee gltf['animations'][0].name == 'Walk' and gltf['animations'][1].name == 'Idle'
    by reordering only the JSON animations array if Blender exported them alphabetically.
    """
    with open(glb_path, "rb") as f:
        data = f.read()

    magic, version, total_len = struct.unpack_from("<III", data, 0)
    if magic != 0x46546C67:
        raise RuntimeError("Invalid GLB magic header")

    json_len, json_type = struct.unpack_from("<II", data, 12)
    if json_type != 0x4E4F534A:
        raise RuntimeError("Invalid GLB JSON chunk")

    json_start = 20
    json_end = json_start + json_len
    gltf = json.loads(data[json_start:json_end].decode("utf-8"))
    rest = data[json_end:]

    anims = gltf.get("animations", [])
    names = [a.get("name") for a in anims]
    if names == ["Walk", "Idle"]:
        print("[Export] GLB animation order already optimal: ['Walk', 'Idle']")
        return

    order = {"Walk": 0, "Idle": 1}
    anims.sort(key=lambda a: order.get(a.get("name"), 99))
    gltf["animations"] = anims
    new_names = [a.get("name") for a in anims]
    print(f"[Export] Reordered GLB animations: {names} -> {new_names}")

    new_json_bytes = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    pad = (4 - (len(new_json_bytes) % 4)) % 4
    new_json_bytes += b" " * pad

    new_total_len = 12 + 8 + len(new_json_bytes) + len(rest)
    with open(glb_path, "wb") as f:
        f.write(struct.pack("<III", magic, version, new_total_len))
        f.write(struct.pack("<II", len(new_json_bytes), json_type))
        f.write(new_json_bytes)
        f.write(rest)


def main():
    out_path = parse_output_path()
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    tmp_dir = tempfile.mkdtemp(prefix="howls_castle_export_")

    try:
        arm, castle_meshes, loc_mesh_names = filter_scene()
        orig_body_mesh_names = {o.name for o in castle_meshes if o.parent_type == "BONE"}

        # Sample reference poses BEFORE any skinning modification (verify fidelity)
        walk_act_raw = find_action("Walk")
        ref_body_name = "A   天文舱   /   meridian plates"
        ref_foot_name = "I    右前   /   articulated talons"
        ref_samples = sample_reference_world_positions(arm, walk_act_raw, ref_body_name, ref_foot_name)

        # 1. Remove BEVEL modifiers
        remove_bevel_modifiers(castle_meshes)

        # 2. Extract Seam wash material mapping & bake Seam wash into COLOR_0
        wash_by_mat = extract_seam_wash_materials(castle_meshes)
        bake_seam_wash_to_color0(castle_meshes, wash_by_mat)

        # 3. Convert all 95 BONE-parented meshes to ARMATURE skinning & bake rest transforms
        convert_all_to_armature_skinning(arm, castle_meshes)

        # Verify skinning conversion fidelity BEFORE decimation
        post_samples = sample_reference_world_positions(arm, walk_act_raw, ref_body_name, ref_foot_name)
        max_body_err = max((post_samples[f][0] - ref_samples[f][0]).length for f in ref_samples)
        max_foot_err = max((post_samples[f][1] - ref_samples[f][1]).length for f in ref_samples)
        print(f"[Export] Skinning fidelity check vs original BONE-parented pose: max_body_err={max_body_err:.6f}m, max_foot_err={max_foot_err:.6f}m")
        if max_body_err > 1e-3 or max_foot_err > 1e-3:
            raise RuntimeError(f"Skinning conversion drift detected! body={max_body_err}, foot={max_foot_err}")

        # 4. Careful UV- & Material-preserving decimation (Locomotion 100% untouched)
        apply_tiered_decimation(arm, castle_meshes, loc_mesh_names)

        # 5. Join into 3 clean skinned meshes (Castle_Body, Castle_Locomotion, Castle_Animated)
        joined_objs = join_castle_meshes(arm, castle_meshes, loc_mesh_names, orig_body_mesh_names)

        # 6. Synthesize 512x512 BaseColor PNGs & 3 shared tangent-space Normal PNGs
        rebuild_materials_and_textures(joined_objs, tmp_dir)

        # 7. Clean animations (Walk + Idle only)
        prepare_animations(arm)

        # 8. Export GLB
        print(f"[Export] Exporting GLB to {out_path} ...")
        bpy.ops.export_scene.gltf(
            filepath=out_path,
            export_format="GLB",
            export_image_format="AUTO",
            export_materials="EXPORT",
            export_colors=True,
            export_texcoords=True,
            export_normals=True,
            export_tangents=False,
            export_yup=True,
            export_animations=True,
            export_animation_mode="ACTIONS",
            export_force_sampling=True,
            export_frame_step=1,
            export_anim_slide_to_zero=True,
            export_def_bones=False,
            export_skins=True,
            export_all_influences=False,
            export_draco_mesh_compression_enable=False,
            export_cameras=False,
            export_lights=False,
            export_extras=False,
        )

        # 9. Guarantee Walk is clip 0 and Idle is clip 1
        ensure_walk_is_clip_zero(out_path)

        size_mb = os.path.getsize(out_path) / (1024.0 * 1024.0)
        print(f"[Export] DONE! Saved {out_path} ({size_mb:.2f} MB)")
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


if __name__ == "__main__":
    main()
