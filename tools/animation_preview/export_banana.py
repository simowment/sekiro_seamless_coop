"""Bake a supported Wolf clip onto a local Banana Agent rig and export one animated GLB.

Runs as a separate process using Blender's Python module and the UEFormat importer.
No meshes, textures, animation data, or add-ons are bundled with this tool.
"""
import json
import math
import sys
from pathlib import Path

import bpy
from mathutils import Matrix, Quaternion, Vector
from io_scene_ueformat.importer.import_context import UEFormatImport
from io_scene_ueformat.options import UEModelOptions

if len(sys.argv) != 4:
    raise SystemExit('Usage: export_banana.py POSE_JSON MODEL_DIRECTORY OUTPUT_GLB')
pose_file, source, output = map(Path, sys.argv[1:])
sequence = json.loads(pose_file.read_text(encoding='utf-8-sig'))
ability = sequence['clip'] == 'a102_316000'
if not ability and sequence['clip'] != 'a050_300000':
    raise SystemExit('This retarget profile supports Ichimonji and the sword thrust.')
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def paint(name, color, roughness=0.47, metal=0.0, texture=None):
    mat = bpy.data.materials.new(name)
    mat.diffuse_color = (*color, 1)
    shader = mat.node_tree.nodes.get('Principled BSDF')
    shader.inputs['Base Color'].default_value = (*color, 1)
    shader.inputs['Roughness'].default_value = roughness
    shader.inputs['Metallic'].default_value = metal
    if texture:
        node = mat.node_tree.nodes.new('ShaderNodeTexImage')
        node.image = bpy.data.images.load(str(source / texture), check_existing=True)
        mat.node_tree.links.new(node.outputs['Color'], shader.inputs['Base Color'])
    return mat


importer = UEFormatImport(UEModelOptions(import_sockets=False, import_morph_targets=False))
rig = importer.import_file(source / 'M_MED_BananaAgent.uemodel')
face_rig = importer.import_file(source / 'M_MED_BananaAgent_FaceAcc.uemodel')
body = next(o for o in rig.children if o.type == 'MESH')
face = next(o for o in face_rig.children if o.type == 'MESH')
# Keep the face's own peel bones; the body rig has no weights/bones for those flaps.
shared_face_bones = [(bone, rig.pose.bones[bone.name]) for bone in face_rig.pose.bones if bone.name in rig.pose.bones]
body.data.materials[0] = paint('Banana Agent suit', (0.13, 0.09, 0.05), texture='T_Banana_Agent_Brown_Body_D.png')
face.data.materials[0] = paint('Banana Agent face', (0.9, 0.6, 0.025), texture='T_M_MED_Banana_Agent_Head_D.png')


def blend_world(values):
    world = {}
    for record, transform in zip(sequence['rest'], values, strict=True):
        p = record['parent']
        q = Quaternion(transform[3:]).normalized()
        m = Matrix.Translation(transform[:3]) @ q.to_matrix().to_4x4()
        if p >= 0:
            m = world[sequence['rest'][p]['name']] @ m
        world[record['name']] = m
    return world


src_rest = blend_world([row['transform'] for row in sequence['rest']])
tgt_rest = {b.name: b.matrix_local.copy() for b in rig.data.bones}


def basis(right, up, toe_forward):
    right = right.normalized()
    vertical = (up - right * up.dot(right)).normalized()
    forward = right.cross(vertical)
    if forward.dot(toe_forward) < 0:
        forward.negate()
    return Matrix((right, vertical, forward)).transposed()


source_basis = basis(src_rest['R_Thigh'].translation - src_rest['L_Thigh'].translation, Vector((0, 1, 0)),
                     src_rest['R_Toe0'].translation - src_rest['R_Foot'].translation)
target_basis = basis(tgt_rest['thigh_r'].translation - tgt_rest['thigh_l'].translation, Vector((0, 0, 1)),
                     tgt_rest['ball_r'].translation - tgt_rest['foot_r'].translation)
convert = target_basis @ source_basis.transposed()
inverse_convert = convert.transposed()
mapping = {'pelvis': 'Pelvis', 'spine_01': 'Spine', 'spine_02': 'Spine1', 'spine_04': 'Spine2', 'neck_01': 'Neck', 'head': 'Head'}
axis_pairs = {}
for side in ('l', 'r'):
    for target, original in (('clavicle', 'Clavicle'), ('upperarm', 'UpperArm'), ('lowerarm', 'Forearm'),
                             ('hand', 'Hand'), ('thigh', 'Thigh'), ('calf', 'Calf'), ('foot', 'Foot'), ('ball', 'Toe0')):
        mapping[f'{target}_{side}'] = f'{side.upper()}_{original}'
    for start, end in (('upperarm', 'lowerarm'), ('lowerarm', 'hand'), ('thigh', 'calf'), ('calf', 'foot'), ('foot', 'ball')):
        axis_pairs[f'{start}_{side}'] = f'{end}_{side}'

turn = {}
for target, original in mapping.items():
    tgt_q = tgt_rest[target].to_quaternion()
    align = Quaternion()
    if target in axis_pairs:
        child = axis_pairs[target]
        tgt_axis = tgt_rest[child].translation - tgt_rest[target].translation
        src_axis = convert @ (src_rest[mapping[child]].translation - src_rest[original].translation)
        align = tgt_axis.normalized().rotation_difference(src_axis.normalized())
    turn[target] = align @ tgt_q


def mesh_part(name, verts, faces, mat, parent=None):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    scene.collection.objects.link(obj)
    obj.parent = parent
    obj.data.materials.append(mat)
    return obj


def cylinder(name, radius, depth, z, mat, parent):
    bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=radius, depth=depth, location=(0, 0, z))
    obj = bpy.context.object
    obj.name = name
    obj.parent = parent
    obj.data.materials.append(mat)
    mod = obj.modifiers.new('Soft edges', 'BEVEL')
    mod.width = 0.004
    mod.segments = 2
    return obj


sword = bpy.data.objects.new('Preview sword', None)
scene.collection.objects.link(sword)
sword.rotation_mode = 'QUATERNION'
steel = paint('Satin steel', (0.47, 0.60, 0.74), roughness=0.24, metal=0.62)
edge = paint('Polished edge', (0.75, 0.81, 0.88), roughness=0.2, metal=0.55)
wrap = paint('Charcoal grip', (0.06, 0.085, 0.11), roughness=0.67)
bronze = paint('Bronze fittings', (0.43, 0.27, 0.09), roughness=0.33, metal=0.62)
grip_length = 0.30 if ability else 0.19
grip_base = .11 - grip_length
cylinder('Grip', 0.017 if ability else 0.024, grip_length, .11 - grip_length/2, wrap, sword)
cylinder('Guard', 0.06, 0.024, 0.109, bronze, sword)
cylinder('Pommel', 0.021, 0.016, grip_base, bronze, sword)
blade_verts = []
for x, z, w in ((0, 0.121, 0.029), (0.025, 0.7, 0.024), (0.055, 0.93, 0.012), (0.077, 0.987, 0)):
    blade_verts.extend(((x-w, 0, z), (x, 0.009, z), (x+w, 0, z), (x, -0.009, z)))
blade = mesh_part('Tapered blade', blade_verts, [(j+i,j+(i+1)%4,j+4+(i+1)%4,j+4+i) for j in (0,4,8) for i in range(4)], steel, sword)
blade.data.materials.append(edge)
for i, poly in enumerate(blade.data.polygons):
    poly.material_index = int(i % 4 in (0, 3))


src_frames = [blend_world(row) for row in sequence['frames']]
root_motion = sequence['root_motion']
# These weapon axes were checked against the native weapon track for each clip.
blade_axis = Vector((0, 1, 0)) if ability else Vector((0, 0, 1))
weapon_axis = Vector((0, 0, 1)).rotation_difference(blade_axis)


def smoothstep(start, end, frame):
    x = min(1.0, max(0.0, (frame-start)/(end-start)))
    return x*x*(3.0-2.0*x)


def set_armature_rotation(pose_bone, desired):
    parent_pose = pose_bone.parent.matrix.to_quaternion()
    rest_local = pose_bone.parent.bone.matrix_local.to_quaternion().inverted() @ pose_bone.bone.matrix_local.to_quaternion()
    pose_bone.rotation_quaternion = rest_local.inverted() @ parent_pose.inverted() @ desired


def solve_wrist(side, wrist, orientation):
    upper = rig.pose.bones[f'upperarm_{side}']
    fore = rig.pose.bones[f'lowerarm_{side}']
    hand = rig.pose.bones[f'hand_{side}']
    shoulder, old_elbow, old_wrist = upper.head.copy(), fore.head.copy(), hand.head.copy()
    a, b = (old_elbow-shoulder).length, (old_wrist-old_elbow).length
    reach = wrist - shoulder
    if reach.length < 1e-5:
        return
    direction = reach.normalized()
    length = min(a+b-.002, max(abs(a-b)+.002, reach.length))
    wanted_wrist = shoulder + direction*length
    bend = old_elbow - shoulder
    bend -= direction * bend.dot(direction)
    if bend.length < 1e-5:
        bend = direction.cross(Vector((1,0,0)))
    along = (a*a - b*b + length*length) / (2*length)
    elbow = shoulder + along*direction + math.sqrt(max(0.0,a*a-along*along))*bend.normalized()
    change = (old_elbow-shoulder).normalized().rotation_difference((elbow-shoulder).normalized())
    set_armature_rotation(upper, change @ upper.matrix.to_quaternion())
    bpy.context.view_layer.update()
    change = (hand.head-fore.head).normalized().rotation_difference((wanted_wrist-fore.head).normalized())
    set_armature_rotation(fore, change @ fore.matrix.to_quaternion())
    bpy.context.view_layer.update()
    set_armature_rotation(hand, orientation)
    bpy.context.view_layer.update()


hand_grip = {s: Vector((sign*.104, sign*.021, 0)) for s,sign in (('r',-1),('l',1))}
hand_axis = {'r': Vector((0,0,1)), 'l': Vector((0,0,-1))}
grip_errors = []


def curl_fingers(side, amount):
    hand_matrix = tgt_rest[f'hand_{side}']
    # Bend toward the side of the palm that the imported fingers already curl toward.
    palm_axis = hand_matrix.to_quaternion() @ Vector((0,0,1))
    for finger in ('index','middle','ring','pinky'):
        for joint, degrees in enumerate((43, 28, 23), start=1):
            finger_bone = rig.pose.bones[f'{finger}_{joint:02}_{side}']
            axis_local = finger_bone.bone.matrix_local.to_quaternion().inverted() @ palm_axis
            finger_bone.rotation_quaternion = Quaternion(axis_local, math.radians(degrees*amount))
    for joint, degrees in enumerate((24, 16, 9), start=1):
        name = f'thumb_{joint:02}_{side}'
        bone = rig.pose.bones[name]
        pivot = tgt_rest[name].translation
        to_grip = (hand_matrix @ hand_grip[side]) - pivot
        direction = tgt_rest[f'thumb_{joint+1:02}_{side}'].translation-pivot if joint < 3 else tgt_rest[name].to_quaternion() @ Vector((0,1,0))
        axis = bone.bone.matrix_local.to_quaternion().inverted() @ direction.cross(to_grip).normalized()
        if axis.length > 1e-5:
            bone.rotation_quaternion = Quaternion(axis, math.radians(degrees*amount))


def hold_sword(index, blade_direction):
    right = rig.pose.bones['hand_r']
    left = rig.pose.bones['hand_l']
    support = 0.0
    if ability:
        support = smoothstep(8, 19, index) * (1.0 - smoothstep(69, 81, index))
    first_slot = .045 if ability else .025
    second_slot = -.100
    right_pose = right.matrix.to_quaternion()
    right_goal = (right_pose @ hand_axis['r']).rotation_difference(blade_direction) @ right_pose
    set_armature_rotation(right, right_goal)
    curl_fingers('r', 1.0)
    bpy.context.view_layer.update()

    left_pose = left.matrix.to_quaternion()
    left_goal = (left_pose @ hand_axis['l']).rotation_difference(blade_direction) @ left_pose
    right_contact = right.head + right_goal @ hand_grip['r']
    handle_center = right_contact - blade_direction*first_slot
    if support > 0.0:
        left_at_handle = handle_center + blade_direction*second_slot
        wrist_at_handle = left_at_handle - left_goal @ hand_grip['l']
        target_wrist = left.head.lerp(wrist_at_handle, support)
        # If the reach limit would leave the supporting hand in the air, move the grip
        # just enough toward the left shoulder and let the leading arm follow it.
        shoulder = rig.pose.bones['upperarm_l'].head
        max_reach = (rig.pose.bones['lowerarm_l'].head-shoulder).length + (left.head-rig.pose.bones['lowerarm_l'].head).length - .008
        reach = target_wrist-shoulder
        if reach.length > max_reach:
            correction = reach.normalized() * min(.17, reach.length-max_reach)
            solve_wrist('r', right.head-correction, right_goal)
            right_contact = right.head + right_goal @ hand_grip['r']
            handle_center = right_contact - blade_direction*first_slot
            left_at_handle = handle_center + blade_direction*second_slot
            target_wrist = left.head.lerp(left_at_handle-left_goal @ hand_grip['l'], support)
        solve_wrist('l', target_wrist, left_pose.slerp(left_goal, support))
        if support > .99:
            grip_errors.append((left.head + left.matrix.to_quaternion() @ hand_grip['l'] - left_at_handle).length)
    curl_fingers('l', .10 + support*.9)
    return handle_center


def apply_frame(index):
    current = src_frames[index]
    rotations = {}
    for bone in rig.pose.bones:
        name = bone.name
        parent_rest = bone.parent.bone.matrix_local.to_quaternion() if bone.parent else Quaternion()
        parent_now = rotations[bone.parent.name] if bone.parent else Quaternion()
        rest_local = parent_rest.inverted() @ tgt_rest[name].to_quaternion()
        if name in mapping:
            original = mapping[name]
            native_delta = current[original].to_3x3() @ src_rest[original].to_3x3().transposed()
            # Change the basis of each rotation; converting the reflected basis itself
            # to a quaternion would either drop the reflection or swap the attack's sides.
            desired = (convert @ native_delta @ inverse_convert).to_quaternion() @ turn[name]
            delta = rest_local.inverted() @ parent_now.inverted() @ desired
        else:
            desired = parent_now @ rest_local
            delta = Quaternion()
        rotations[name] = desired
        bone.rotation_mode = 'QUATERNION'
        bone.rotation_quaternion = delta.normalized()
    pelvis = rig.pose.bones['pelvis']
    shift = convert @ (current['Pelvis'].translation - src_rest['Pelvis'].translation)
    pelvis.location = tgt_rest['pelvis'].to_quaternion().inverted() @ (shift * 0.85)
    rig.location = (convert @ Vector(root_motion[index][:3])) * .8
    bpy.context.view_layer.update()
    evaluated = body.evaluated_get(bpy.context.evaluated_depsgraph_get())
    floor_z = min((evaluated.matrix_world @ v.co).z for v in evaluated.data.vertices)
    rig.location.z += .004 - floor_z
    bpy.context.view_layer.update()
    source_grip = current['R_Weapon'].to_quaternion() @ weapon_axis
    blade_direction = convert @ (source_grip @ Vector((0, 0, 1)))
    blade_normal = convert @ (source_grip @ Vector((0, 1, 0)))
    grip = hold_sword(index, blade_direction)
    sword.location = rig.matrix_world @ grip
    sword.rotation_quaternion = Matrix((blade_normal.cross(blade_direction), blade_normal, blade_direction)).transposed().to_quaternion()
    face_rig.location = rig.location
    for extra, main in shared_face_bones:
        extra.rotation_mode = 'QUATERNION'
        extra.matrix_basis = main.matrix_basis
    bpy.context.view_layer.update()


def bake_keyframes(frame, index):
    scene.frame_set(frame)
    apply_frame(index)
    for armature in (rig, face_rig):
        armature.keyframe_insert('location', frame=frame)
        for bone in armature.pose.bones:
            if bone.rotation_mode != 'QUATERNION':
                continue
            bone.keyframe_insert('rotation_quaternion', frame=frame)
            if bone.name == 'pelvis':
                bone.keyframe_insert('location', frame=frame)
    sword.keyframe_insert('location', frame=frame)
    sword.keyframe_insert('rotation_quaternion', frame=frame)


scene.render.fps = round(sequence['fps'])
scene.frame_start = 1
scene.frame_end = len(src_frames)
for index in range(len(src_frames)):
    bake_keyframes(index + 1, index)
scene.frame_set(1)
bpy.ops.export_scene.gltf(filepath=str(output), export_format='GLB',
                          export_animation_mode='ACTIVE_ACTIONS', export_animations=True)
if grip_errors:
    print(f'Maximum support-hand contact offset: {max(grip_errors)*1000:.1f} mm')
