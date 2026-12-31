#pragma once
// Steering wheel of a mod car's own .glb: nodes whose name (or a parent's) contains "steering" or "steer_wheel".
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace gt4r::race::steering {

// Index just past the JSON value starting at `i`.
inline size_t skip(const std::string& s, size_t i) {
    int depth = 0;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '"') {
            for (++i; i < s.size() && s[i] != '"'; ++i)
                if (s[i] == '\\') ++i;
            if (depth == 0) return i + 1;
        } else if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') {
            if (depth == 0) return i;
            if (--depth == 0) return i + 1;
        } else if (depth == 0 && c == ',') return i;
    }
    return i;
}
inline size_t space(const std::string& s, size_t i) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return i;
}
struct Span { size_t key = 0, begin = 0, end = 0; };
// The value of `key` in the object starting at `obj` (its own keys only).
inline Span member(const std::string& s, size_t obj, const std::string& key) {
    size_t i = space(s, obj + 1);
    while (i < s.size() && s[i] == '"') {
        const size_t k = i, ke = skip(s, i);
        const size_t v = space(s, space(s, ke) + 1), ve = skip(s, v);
        if (s.compare(k + 1, ke - k - 2, key) == 0) return {k, v, ve};
        i = space(s, ve);
        if (i >= s.size() || s[i] != ',') break;
        i = space(s, i + 1);
    }
    return {};
}

// A copy of the .glb keeping only the steering meshes (`keep`) or everything but them; empty when it has none.
// Same length: a dropped node's "mesh" member is blanked with spaces.
template <class Bytes>
Bytes split(const Bytes& glb, bool keep) {
    if (glb.size() < 20) return {};
    size_t len = 0;
    for (int b = 0; b < 4; ++b) len |= size_t(static_cast<unsigned char>(glb[12 + b])) << (8 * b);
    if (len > glb.size() - 20) return {};
    std::string s(len, ' ');
    for (size_t i = 0; i < len; ++i) s[i] = static_cast<char>(glb[20 + i]);
    const Span nodes = member(s, space(s, 0), "nodes");
    if (!nodes.begin) return {};
    std::vector<Span> mesh;
    std::vector<std::vector<size_t>> children;
    std::vector<char> hit;
    for (size_t i = space(s, nodes.begin + 1); i < s.size() && s[i] == '{';) {
        const Span name = member(s, i, "name"), kids = member(s, i, "children");
        mesh.push_back(member(s, i, "mesh"));
        std::string n = name.begin ? s.substr(name.begin, name.end - name.begin) : std::string();
        for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        hit.push_back(n.find("steering") != std::string::npos || n.find("steer_wheel") != std::string::npos);
        children.emplace_back();
        if (kids.begin)
            for (size_t k = kids.begin + 1; k < kids.end - 1; ++k)
                if (std::isdigit(static_cast<unsigned char>(s[k]))) {
                    children.back().push_back(std::stoul(s.substr(k)));
                    while (std::isdigit(static_cast<unsigned char>(s[k]))) ++k;
                }
        i = space(s, skip(s, i));
        if (i < s.size() && s[i] == ',') i = space(s, i + 1);
    }
    for (bool more = true; more;) {
        more = false;
        for (size_t i = 0; i < hit.size(); ++i)
            if (hit[i])
                for (size_t c : children[i])
                    if (c < hit.size() && !hit[c]) hit[c] = 1, more = true;
    }
    bool any = false;
    for (size_t i = 0; i < hit.size(); ++i) any = any || (hit[i] && mesh[i].begin);
    if (!any) return {};
    Bytes out = glb;
    for (size_t i = 0; i < hit.size(); ++i) {
        if (!mesh[i].begin || bool(hit[i]) == keep) continue;
        size_t a = mesh[i].key, b = mesh[i].end;
        const size_t after = space(s, b);
        if (s[after] == ',') b = after + 1;
        else {
            size_t before = a;
            while (before && std::isspace(static_cast<unsigned char>(s[before - 1]))) --before;
            if (before && s[before - 1] == ',') a = before - 1;
        }
        for (size_t k = a; k < b; ++k) out[20 + k] = static_cast<typename Bytes::value_type>(' ');
    }
    return out;
}

struct Pivot { float center[3] = {0, 0, 0}; float axis[3] = {0, 0, 1}; };
// Centre: middle of the bounds. Axis: the thinnest direction of the wheel in the y-z plane, z > 0.
inline Pivot pivot(const std::vector<float>& xyz) {
    Pivot p;
    const size_t n = xyz.size() / 3;
    if (!n) return p;
    double mean[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k) {
        float lo = xyz[size_t(k)], hi = lo;
        for (size_t i = 0; i < n; ++i) lo = std::min(lo, xyz[3 * i + k]), hi = std::max(hi, xyz[3 * i + k]), mean[k] += xyz[3 * i + k];
        p.center[k] = 0.5f * (lo + hi), mean[k] /= double(n);
    }
    double yy = 0, yz = 0, zz = 0;
    for (size_t i = 0; i < n; ++i) {
        const double y = xyz[3 * i + 1] - mean[1], z = xyz[3 * i + 2] - mean[2];
        yy += y * y, yz += y * z, zz += z * z;
    }
    const double t = 0.5 * std::atan2(2 * yz, yy - zz);
    double ay = -std::sin(t), az = std::cos(t);
    if (az < 0) ay = -ay, az = -az;
    p.axis[1] = float(ay), p.axis[2] = float(az);
    return p;
}

} // namespace gt4r::race::steering
