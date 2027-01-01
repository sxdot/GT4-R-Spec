#include "gt4r/formats/model/dash_glb.h"

#include "base/file.h"
#include "formats/json.h"
#include "formats/png_reader.h"

#include <algorithm>
#include <cstring>
#include <map>

namespace gt4r::dash {

namespace {

namespace scene = gt3r::scene;
using db::ModCarDash;
using gt3r::json::Value;

constexpr size_t kHead = 20; // the file's header and the JSON chunk's

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
// A name without the number Blender adds to a second object of it ("shift.001").
std::string unnumbered(const std::string& name) {
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == name.size() || name.find_first_not_of("0123456789", dot + 1) != std::string::npos) return name;
    return name.substr(0, dot);
}

std::string_view json_of(ByteSpan glb) {
    if (glb.size() < kHead || std::memcmp(glb.data(), "glTF", 4) != 0) throw FormatError("not a .glb file");
    const size_t size = rd32(glb, 12);
    if (rd32(glb, 16) != 0x4E4F534A || size > glb.size() - kHead) throw FormatError("glTF: truncated file");
    return {reinterpret_cast<const char*>(glb.data()) + kHead, size};
}

// Each node's object (its index, -1 none): by its own name, else the nearest named node's above it.
std::vector<int> node_objects(const Value& doc, const std::vector<std::string>& objects) {
    const auto object = [&](const Value& node) {
        const std::string name = lower(node["name"].string());
        for (const std::string& known : {name, unnumbered(name)})
            if (const auto it = std::find(objects.begin(), objects.end(), known); it != objects.end()) return int(it - objects.begin());
        return -1;
    };
    const std::vector<Value>& nodes = doc["nodes"].items();
    std::vector<int> parent(nodes.size(), -1), out(nodes.size(), -1);
    for (size_t i = 0; i < nodes.size(); ++i)
        for (const Value& child : nodes[i]["children"].items())
            if (const int k = child.integer(-1); k >= 0 && size_t(k) < nodes.size()) parent[size_t(k)] = int(i);
    for (size_t i = 0; i < nodes.size(); ++i) {
        int at = int(i);
        for (int depth = 0; at >= 0 && depth < 64 && out[i] < 0; ++depth, at = parent[size_t(at)]) out[i] = object(nodes[size_t(at)]);
    }
    return out;
}

std::vector<std::string> missing_in(std::string_view json, const std::vector<std::string>& objects) {
    const Value doc = Value::parse(json);
    const std::vector<int> owner = node_objects(doc, objects);
    std::vector<bool> found(objects.size());
    for (size_t i = 0; i < owner.size(); ++i)
        if (owner[i] >= 0 && doc["nodes"][i].has("mesh")) found[size_t(owner[i])] = true;
    std::vector<std::string> out;
    for (size_t i = 0; i < objects.size(); ++i)
        if (!found[i]) out.push_back(objects[i]);
    return out;
}

// Objects of a file one at a time: the file is copied once, and its JSON chunk, with room for the whole of it, written anew
// for each.
class Objects {
public:
    Objects(ByteSpan glb, const std::vector<std::string>& objects) : names_(objects), doc_(Value::parse(json_of(glb))) {
        owner_ = node_objects(doc_, objects);
        room_ = (std::max(doc_.dump().size(), json_of(glb).size()) + 3) & ~size_t(3);
        const ByteSpan rest = glb.subspan(kHead + json_of(glb).size());
        file_.reserve(kHead + room_ + rest.size());
        file_.assign(glb.begin(), glb.begin() + kHead);
        file_.resize(kHead + room_, u8(' '));
        file_.insert(file_.end(), rest.begin(), rest.end());
        const u32 total = u32(file_.size()), json = u32(room_);
        std::memcpy(file_.data() + 8, &total, 4), std::memcpy(file_.data() + 12, &json, 4);
        Value* nodes = doc_.member("nodes");
        for (size_t i = 0; i < owner_.size(); ++i) {
            mesh_.push_back(doc_["nodes"][i]["mesh"]);
            if (nodes) nodes->item(i)->erase("mesh");
        }
        bare_ = doc_;
        if (Value* meshes = bare_.member("meshes"))
            for (size_t i = 0; i < meshes->size(); ++i)
                if (Value* prims = meshes->item(i)->member("primitives"))
                    for (size_t k = 0; k < prims->size(); ++k) prims->item(k)->erase("material");
    }
    // The object's nearest level; no meshes when the file lacks it. `bare`: its shape alone, without its materials.
    scene::Model load(const std::string& object, bool bare, const gt3r::GlbOptions& options, const std::string& name) {
        const auto it = std::find(names_.begin(), names_.end(), object);
        const int want = it == names_.end() ? -2 : int(it - names_.begin());
        Value& doc = bare ? bare_ : doc_;
        Value* nodes = doc.member("nodes");
        bool any = false;
        for (size_t i = 0; i < owner_.size(); ++i)
            if (owner_[i] == want && mesh_[i].is_number()) nodes->item(i)->set("mesh", mesh_[i]), any = true;
        if (!any) return {};
        const std::string text = doc.dump();
        for (size_t i = 0; i < owner_.size(); ++i)
            if (owner_[i] == want) nodes->item(i)->erase("mesh");
        if (text.size() > room_) throw FormatError("glTF: object " + object);
        std::fill(std::copy(text.begin(), text.end(), file_.begin() + kHead), file_.begin() + ptrdiff_t(kHead + room_), u8(' '));
        scene::Model m = gt3r::load_glb(file_, options, name);
        std::erase_if(m.meshes, [](const scene::Mesh& mesh) { return mesh.lod > 0 || mesh.indices.size() < 3; });
        for (scene::Mesh& mesh : m.meshes) mesh.lod = 0;
        return m;
    }

private:
    std::vector<std::string> names_;
    Value doc_, bare_; // without any node's mesh; `bare_` without materials too
    std::vector<int> owner_;
    std::vector<Value> mesh_; // by node
    size_t room_ = 0;
    Bytes file_;
};

int texture_in(scene::Model& out, const scene::Texture& t) {
    for (size_t i = 0; i < out.textures.size(); ++i) {
        const scene::Texture& o = out.textures[i];
        if (o.width == t.width && o.height == t.height && o.clamp_u == t.clamp_u && o.clamp_v == t.clamp_v && o.rgba == t.rgba) return int(i);
    }
    out.textures.push_back(t);
    return int(out.textures.size()) - 1;
}

// Read at night as by day: no light falls on them.
void glow(scene::Primitive& p) {
    p.flags |= scene::kUnlit;
    p.material = {};
}

} // namespace

scene::Texture decode_picture(ByteSpan png) {
    const auto size = gt3r::png_size(png);
    if (!size) throw FormatError("is not a PNG");
    if (size->first > kMaxPicture || size->second > kMaxPicture) throw FormatError("is larger than " + std::to_string(kMaxPicture) + " x " + std::to_string(kMaxPicture));
    if (!size->first || size->first % u32(ModCarDash::kCells)) throw FormatError("does not divide into 11 cells: its width is " + std::to_string(size->first));
    gt3r::PngImage image = gt3r::decode_png(png, kMaxPicture);
    scene::Texture t;
    t.name = "dash_digits";
    t.width = image.width, t.height = image.height;
    t.rgba = std::move(image.rgba);
    t.clamp_u = t.clamp_v = true;
    return t;
}

std::vector<std::string> missing_objects(ByteSpan glb, const std::vector<std::string>& objects) { return missing_in(json_of(glb), objects); }

std::vector<std::string> missing_objects(const std::string& path, const std::vector<std::string>& objects) {
    const std::unique_ptr<gt3r::File> file = gt3r::File::open(path);
    if (!file || file->size() < kHead) throw FormatError("not a .glb file");
    const Bytes head = file->read_at(0, kHead);
    if (rd32(head, 12) > file->size() - kHead) throw FormatError("glTF: truncated file");
    return missing_objects(file->read_at(0, kHead + size_t(rd32(head, 12))), objects);
}

Bytes without_objects(ByteSpan glb, const std::vector<std::string>& objects) {
    const std::string_view json = json_of(glb);
    Value doc = Value::parse(json);
    const std::vector<int> owner = node_objects(doc, objects);
    Value* nodes = doc.member("nodes");
    for (size_t i = 0; i < owner.size(); ++i)
        if (owner[i] >= 0) nodes->item(i)->erase("mesh");
    std::string text = doc.dump();
    text.resize((text.size() + 3) & ~size_t(3), ' ');
    const ByteSpan rest = glb.subspan(kHead + json.size());
    Bytes out;
    out.reserve(kHead + text.size() + rest.size());
    out.assign(glb.begin(), glb.begin() + kHead);
    out.insert(out.end(), text.begin(), text.end());
    out.insert(out.end(), rest.begin(), rest.end());
    const u32 total = u32(out.size()), size = u32(text.size());
    std::memcpy(out.data() + 8, &total, 4), std::memcpy(out.data() + 12, &size, 4);
    return out;
}

Models build(ByteSpan glb, const ModCarDash& dash, const Picture& picture, const gt3r::GlbOptions& given, const std::string& name) {
    gt3r::GlbOptions options = given;
    options.reflections = false, options.generate_lods = false;
    options.layer.clear(), options.livery = nullptr, options.livery_paint.reset();
    Objects objects(glb, dash.objects());
    Models out;
    if (!dash.tach.points.empty()) out.needle[0] = objects.load(std::string(ModCarDash::kTach), false, options, name);
    if (!dash.speed.points.empty()) out.needle[1] = objects.load(std::string(ModCarDash::kSpeed), false, options, name);
    for (scene::Model& needle : out.needle) needle.compute_bounds();

    scene::Model& lit = out.lit;
    lit.name = name;
    std::map<std::string, int> textures; // -1: not read
    size_t place = 0;
    for (const ModCarDash::Digits* number : dash.numbers())
        for (const std::string& object : number->places) {
            const size_t at = place++;
            auto [it, fresh] = textures.try_emplace(number->picture, -1);
            if (fresh)
                if (const std::optional<scene::Texture> t = picture(number->picture)) it->second = texture_in(lit, *t);
            if (it->second < 0) continue;
            const scene::Model flat = objects.load(object, true, options, name);
            for (int cell = 0; cell < ModCarDash::kCells; ++cell)
                for (scene::Mesh mesh : flat.meshes) {
                    mesh.node = ModCarDash::digit(at, cell);
                    for (scene::Vertex& v : mesh.vertices) {
                        v.uv[0] = (float(cell) + std::clamp(v.uv[0], 0.0f, 1.0f)) / float(ModCarDash::kCells);
                        v.uv[1] = std::clamp(v.uv[1], 0.0f, 1.0f);
                        v.color = 0xFFFFFFFFu;
                    }
                    for (scene::Primitive& p : mesh.primitives) {
                        glow(p);
                        p.texture = it->second;
                        p.flags |= scene::kAlphaBlend | scene::kNoDepthWrite | scene::kDoubleSided;
                        p.uv_region[0] = float(cell) / float(ModCarDash::kCells), p.uv_region[2] = float(cell + 1) / float(ModCarDash::kCells);
                        p.uv_region[1] = 0, p.uv_region[3] = 1;
                    }
                    lit.meshes.push_back(std::move(mesh));
                }
        }
    const auto lamp = [&](const std::string& object, int id) {
        scene::Model m = objects.load(object, false, options, name);
        for (scene::Mesh& mesh : m.meshes) {
            mesh.node = id;
            for (scene::Primitive& p : mesh.primitives) {
                glow(p);
                p.flags |= scene::kDoubleSided; // (flat faces, often)
                if (p.texture >= 0) p.texture = texture_in(lit, m.textures[size_t(p.texture)]);
            }
            lit.meshes.push_back(std::move(mesh));
        }
    };
    for (size_t i = 0; i < dash.bar.size(); ++i) lamp(dash.bar[i], dash.segment(i));
    if (!dash.shift.empty()) lamp(dash.shift, dash.light());
    if (!dash.reverse.empty()) lamp(dash.reverse, dash.reverse_sign());
    lit.compute_bounds();
    return out;
}

} // namespace gt4r::dash
