"""Run in Blender 4.5 background mode with -- SOURCE_FBX_FOLDER OUTPUT.glb."""
import hashlib
import json
import math
from pathlib import Path
import sys

import bpy
from mathutils import Matrix

arguments = sys.argv[sys.argv.index("--") + 1:]
folder, output = map(Path, arguments[:2])
takes = tuple(arguments[2:]) or ("idle", "walking", "Happy Walk Backward-2", "left strafe walking", "right strafe walking")


# An optional selection manifest names source-frame ranges in the original FBX.
selection = {}
if len(takes) == 1 and takes[0].endswith(".json"):
    selection = json.loads(Path(takes[0]).read_text())
    takes = tuple(selection)


def load(name):
    path = folder / (name + ".fbx")
    before = set(bpy.data.objects)
    bpy.ops.import_scene.fbx(filepath=str(path))
    objects = set(bpy.data.objects) - before
    rig, = [obj for obj in objects if obj.type == "ARMATURE"]
    print("Source", name, hashlib.sha256(path.read_bytes()).hexdigest(), flush=True)
    return rig, objects


def sample(rig, frame):
    bpy.context.scene.frame_set(frame)
    return {bone.name: (rig.matrix_world @ bone.matrix).copy() for bone in rig.pose.bones}


bpy.ops.wm.read_factory_settings(use_empty=True)
rig, model = load("Y Bot")
rig.animation_data_clear()
# Express bind coordinates in metres before compression on Hazel's native import path.
worlds = {obj: obj.matrix_world.copy() for obj in model if obj.type in {"ARMATURE", "MESH"}}
for obj in [rig, *(item for item in worlds if item.type == "MESH")]:
    obj.data.transform(worlds[obj])
    obj.matrix_world = Matrix.Identity(4)
bpy.context.view_layer.update()
for action in list(bpy.data.actions):
    bpy.data.actions.remove(action)
# Produce one geometry binding with both original material slots.
meshes = sorted((obj for obj in model if obj.type == "MESH"), key=lambda obj: obj.name)
bpy.ops.object.select_all(action="DESELECT")
for obj in meshes:
    obj.select_set(True)
bpy.context.view_layer.objects.active = meshes[0]
bpy.ops.object.join()
# Place a translation-only joint above the hips. Its displacement is the measured
# FBX cycle travel. The hips keep the complete residual performance.
bpy.context.view_layer.objects.active = rig
rig.select_set(True)
bpy.ops.object.mode_set(mode="EDIT")
motion = rig.data.edit_bones.new("CourseMotion")
motion.head, motion.tail = (0,0,0), (0,.1,0)
rig.data.edit_bones["mixamorig:Hips"].parent = motion
bpy.ops.object.mode_set(mode="OBJECT")
references = {}
durations = {}
output_fps = 60 if arguments[2:] else bpy.context.scene.render.fps
for name in takes:
    spec = selection.get(name, {})
    source, objects = load(spec.get("source", name))
    action = source.animation_data.action
    action.name = name
    bones = lambda arm: {b.name: b.parent.name if b.parent else None for b in arm.data.bones}
    target = bones(rig)
    del target["CourseMotion"]
    target["mixamorig:Hips"] = None
    if bones(source) != target:
        raise ValueError("Incompatible hierarchy in " + name)
    start, end = map(int, action.frame_range)
    # This 62-interval take contains two gait cycles. Start on the descending
    # left-foot swing shared by the forward and strafe takes.
    if name == "Happy Walk Backward-2":
        if end - start != 62: raise ValueError("Unexpected backward walk duration")
        start, end = start + 19, start + 50
    if "frames" in spec:
        first, last = spec["frames"]
        if not start <= first < last <= end:
            raise ValueError(f"Invalid source range for {name}")
        start, end = first, last
    source_fps = bpy.context.scene.render.fps / bpy.context.scene.render.fps_base
    spacing = output_fps / source_fps
    durations[name] = (end - start) / source_fps
    frames = sorted({start, end, *range(start, end, 4)})
    references[name] = {round((frame - start) * spacing): sample(source, frame) for frame in frames}
    # FBX may encode different local joint axes on otherwise matching bind skeletons.
    # Transfer the sampled skin transforms through the two bind bases before glTF baking.
    poses = [sample(source, frame) for frame in range(start, end + 1)]
    # Center planar travel over the take to preserve native half-float translation accuracy.
    # This constant offset preserves displacement, foot trajectories and actor-relative rotation.
    root = next(b.name for b in source.data.bones if not b.parent)
    origin = poses[0][root].translation.copy()
    origin.z = 0
    travel = poses[-1][root].translation - origin
    travel.z = 0
    print("Cycle translation",name,tuple(travel),flush=True)
    for matrices in [*poses, *references[name].values()]:
        for matrix in matrices.values():
            matrix.translation -= origin
    bind = {b.name: (source.matrix_world @ b.matrix_local).inverted() @ (rig.matrix_world @ rig.data.bones[b.name].matrix_local)
            for b in source.data.bones}
    action.name = "source-" + name
    for obj in objects:
        bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.actions.remove(action)
    action = bpy.data.actions.new(name)
    rig.animation_data_create().action = action
    action.use_fake_user = True
    prev = {}
    for frame, matrices in enumerate(poses, start):
        wanted = {key: rig.matrix_world.inverted() @ matrix @ bind[key] for key, matrix in matrices.items()}
        carrier = rig.data.bones["CourseMotion"].matrix_local.copy()
        carrier.translation += travel * ((frame - start) / (end - start) - .5)
        wanted["CourseMotion"] = carrier
        for bone in rig.pose.bones:
            parent = bone.parent
            rest = bone.bone.matrix_local
            if parent:
                local = rest.inverted() @ parent.bone.matrix_local @ wanted[parent.name].inverted() @ wanted[bone.name]
            else:
                local = rest.inverted() @ wanted[bone.name]
            t, q, scale = local.decompose()
            if bone.name in prev: q.make_compatible(prev[bone.name])
            prev[bone.name] = q.copy()
            bone.location, bone.rotation_quaternion, bone.scale = t, q, scale
            for field in ("location", "rotation_quaternion", "scale"):
                bone.keyframe_insert(data_path=field,frame=(frame-start)*spacing+1,group=bone.name)
    error = 0.
    for frame in frames:
        offset = round((frame-start)*spacing)
        bound = sample(rig, offset+1)
        for bone, matrix in references[name][offset].items():
            error = max(error, (bound[bone].translation - matrix.translation).length)
    if error > .001:
        raise ValueError(f"{name} binding error {error} metres")
    print("Matched", name, len(frames), "poses, maximum joint error", error, flush=True)
bpy.context.scene.render.fps = output_fps
bpy.context.scene.render.fps_base = 1
bpy.context.scene.frame_set(1)
bpy.ops.export_scene.gltf(filepath=str(output), export_format="GLB", export_animation_mode="ACTIONS",
                          export_force_sampling=True, export_anim_slide_to_zero=True)
rate = bpy.context.scene.render.fps, bpy.context.scene.render.fps_base
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.render.fps, bpy.context.scene.render.fps_base = rate
bpy.ops.import_scene.gltf(filepath=str(output))
rig, = [obj for obj in bpy.context.scene.objects if obj.type == "ARMATURE"]
for track in rig.animation_data.nla_tracks:
    track.mute = True
for name, poses in references.items():
    action = bpy.data.actions.get(name)
    if not action:
        raise ValueError(f"Missing {name} among {list(bpy.data.actions.keys())}")
    rig.animation_data.action = action
    duration = (action.frame_range[1] - action.frame_range[0]) / output_fps
    if not math.isclose(duration, durations[name], abs_tol=0.5/output_fps):
        raise ValueError(f"{name}: expected {durations[name]} seconds, got {duration}")
    error = 0.
    for offset, reference in poses.items():
        actual = sample(rig, int(action.frame_range[0]) + offset)
        for bone, matrix in reference.items():
            error = max(error, (actual[bone].translation - matrix.translation).length)
    print("Round trip", name, error, "metres", flush=True)
    if error > .001:
        raise ValueError(f"{name} GLB position error {error} metres")
