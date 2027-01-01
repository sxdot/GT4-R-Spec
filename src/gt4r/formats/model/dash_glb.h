#pragma once

// The objects a mod car's dash names (formats/db/mod_car_dash.h) in its .glb: which are there, the body without them, and the
// models they are drawn with.

#include "gt4r/base/types.h"
#include "gt4r/formats/db/mod_car_dash.h"

#include "formats/model/gltf.h"
#include "scene/model.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gt4r::dash {

// The largest picture of digits (each side).
constexpr u32 kMaxPicture = 2048;
// A picture of digits from its PNG file; throws FormatError when it is no PNG, too large, or not 11 cells wide.
gt3r::scene::Texture decode_picture(ByteSpan png);

// The objects (in lower case) the file has no mesh for. Only the JSON chunk is read, so the file may end after it. An object
// is a node of that name, ignoring case and Blender's ".001", with the nodes under it. Throws FormatError.
std::vector<std::string> missing_objects(ByteSpan glb, const std::vector<std::string>& objects);
// The same of a file on the disk.
std::vector<std::string> missing_objects(const std::string& path, const std::vector<std::string>& objects);

// The file without these objects' meshes; every node keeps its place.
Bytes without_objects(ByteSpan glb, const std::vector<std::string>& objects);

struct Models {
    std::array<gt3r::scene::Model, 2> needle; // the tachometer's and the speedometer's, as modeled
    gt3r::scene::Model lit;                   // the rest: each mesh's node is its number (ModCarDash::digit, segment ..)
};
// In the loader's frame (x to the right, the front at -z). `picture`: one of ModCarDash::pictures() decoded, none to leave its
// numbers out. What is missing is left out.
using Picture = std::function<std::optional<gt3r::scene::Texture>(const std::string&)>;
Models build(ByteSpan glb, const db::ModCarDash& dash, const Picture& picture, const gt3r::GlbOptions& options, const std::string& name);

} // namespace gt4r::dash
