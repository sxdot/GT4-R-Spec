#!/usr/bin/env python3
"""Run from the repository root. Changes nothing unless every anchor is found exactly once."""
import pathlib, shutil, sys

root = pathlib.Path('.')
here = pathlib.Path(__file__).resolve().parent
files = {}

def edit(path, old, new):
    text = files.get(path) or (root / path).read_text(encoding='utf-8')
    if text.count(old) != 1:
        sys.exit(f'PATCH GAGAL: {path}: anchor ditemukan {text.count(old)}x: {old!r}')
    files[path] = text.replace(old, new)

H, C, W = 'src/gt4r/race/car_visual.h', 'src/gt4r/race/car_visual.cpp', 'src/gt4r/app/race_world.cpp'
if (root / 'src/gt4r/race/mod_steering.h').exists():
    sys.exit('Patch sudah terpasang.')

edit(H, '    std::unique_ptr<Motion> make_motion() const;\n',
     '    std::unique_ptr<Motion> make_motion() const;\n'
     '    bool own_steering() const { return own_steering_; } // a mod body with a steering wheel of its own\n')
edit(H, '            u16 cell = 0;\n', '            u16 cell = 0;\n            std::array<float, 3> axis{0, 0, 1}; // the steering wheel\'s\n')
edit(H, '    std::unique_ptr<Moving> moving_;\n', '    std::unique_ptr<Moving> moving_;\n    bool own_steering_ = false;\n')

edit(C, '#include "gt4r/race/car_lods.h"\n', '#include "gt4r/race/car_lods.h"\n#include "gt4r/race/mod_steering.h"\n')
edit(C, 'int spoiler, std::vector<SpeedPose>& poses) {',
        'int spoiler, std::vector<SpeedPose>& poses, std::optional<scene::Model>& wheel) {')
edit(C, '    scene::Model m = gt3r::load_glb(*b.glb, go, name + "/own");\n',
        '    const auto rest = steering::split(*b.glb, false);\n'
        '    scene::Model m = gt3r::load_glb(rest.empty() ? *b.glb : rest, go, name + "/own");\n'
        '    if (!rest.empty()) {\n'
        '        try {\n'
        '            wheel = gt3r::load_glb(steering::split(*b.glb, true), go, name + "/steering");\n'
        '        } catch (const std::exception& e) {\n'
        '            LOG_WARN("Car %s: steering wheel: %s; it does not turn", name.c_str(), e.what());\n'
        '            m = gt3r::load_glb(*b.glb, go, name + "/own");\n'
        '        }\n'
        '    }\n')
edit(C, '        poses = speed_poses(*b.glb, go, m);\n', '        poses = speed_poses(rest.empty() ? *b.glb : rest, go, m);\n')
edit(C, '    lower(m);\n', '    lower(m);\n    if (wheel) lower(*wheel);\n')
edit(C, '    std::vector<SpeedPose> poses;\n    if (mod && mod->glb) try {',
        '    std::vector<SpeedPose> poses;\n    std::optional<scene::Model> wheel;\n    own_steering_ = false;\n    if (mod && mod->glb) try {')
edit(C, 'opt.generate_mod_lods, spoiler, poses);', 'opt.generate_mod_lods, spoiler, poses, wheel);')
edit(C, '            if (!poses.empty()) {\n                moving_ = std::make_unique<Moving>();\n',
        '            if (!poses.empty() || wheel) {\n                moving_ = std::make_unique<Moving>();\n')
edit(C, '        if (moving_)\n            for (Moving::Part& part : moving_->parts) {\n',
        '        if (own && wheel) {\n'
        '            std::vector<float> xyz;\n'
        '            for (const scene::Mesh& mesh : wheel->meshes) {\n'
        '                if (mesh.lod > 0) continue;\n'
        '                const auto& t = mesh.transform;\n'
        '                for (const scene::Vertex& v : mesh.vertices)\n'
        '                    for (int k = 0; k < 3; ++k) xyz.push_back(t[k] * v.pos[0] + t[k + 4] * v.pos[1] + t[k + 8] * v.pos[2] + t[k + 12]);\n'
        '            }\n'
        '            const steering::Pivot at = steering::pivot(xyz);\n'
        '            Moving::Part part;\n'
        '            part.op = 0x06, part.cell = mdls::kSteeringWheelTurn;\n'
        '            part.axis = {at.axis[0], at.axis[1], at.axis[2]};\n'
        '            part.pivot = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, at.center[0], at.center[1], at.center[2], 1};\n'
        '            part.pivot_inverse = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -at.center[0], -at.center[1], -at.center[2], 1};\n'
        '            to_gpu(part.gpu[size_t(brake)], std::move(*wheel));\n'
        '            moving_->parts.push_back(std::move(part));\n'
        '            own_steering_ = true;\n'
        '            LOG_INFO("Car %s: its own steering wheel turns", name.c_str());\n'
        '        }\n'
        '        if (moving_ && !own)\n            for (Moving::Part& part : moving_->parts) {\n')
edit(C, 'mdls::register_turn(in.steering_wheel * 57.2958f, 0, 0, 1);',
        'mdls::register_turn(in.steering_wheel * 57.2958f, part.axis[0], part.axis[1], part.axis[2]);')

edit(W, '            // The driver\'s seat\'s steering wheel and lever',
        '            // A mod body\'s own wheel without a driver figure: from the front wheels, at the driver\'s ratio (11.25).\n'
        '            if (car_visuals_[i]->own_steering()) in.steering_wheel = 11.25f * 0.5f * (cars[i].wheels[0].steer + cars[i].wheels[1].steer);\n'
        '            // The driver\'s seat\'s steering wheel and lever')

for path, text in files.items():
    (root / path).write_text(text, encoding='utf-8')
shutil.copy(here / 'mod_steering.h', root / 'src/gt4r/race/mod_steering.h')
print('Patch setir terpasang.')
