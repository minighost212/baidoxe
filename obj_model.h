#pragma once

// ============================================================================
//  obj_model.h - Wavefront OBJ / MTL model loader.
//
//  ObjModel owns the parsed geometry of an .obj file together with the diffuse
//  colours read from its referenced .mtl library. Each material group is stored
//  as an independent car::Mesh / GpuMesh pair so it can be submitted with its
//  own base colour through the existing single-uniform renderer.
//
//  The class follows the same RAII pattern as the rest of the renderer:
//  construct -> load() (CPU parse) -> upload() (GPU upload, needs a GL context)
//  -> render() -> destruction frees GPU resources.
// ============================================================================

#include <GL/glew.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "car_model.h"
#include "renderer.h"

class ObjModel {
public:
    ObjModel() = default;
    ~ObjModel() { destroy(); }

    ObjModel(const ObjModel&) = delete;
    ObjModel& operator=(const ObjModel&) = delete;

    // Parse the .obj file (and the .mtl it references). Faces belonging to any
    // material named in excludeMaterials are skipped (useful to drop terrain
    // groups such as "ground" / "walk" and keep the procedural street).
    // When useFileNormals is true the per-vertex `vn` normals stored in the file
    // are used for shading (smooth car bodies); otherwise every triangle keeps
    // its flat face normal, which suits the faceted building shell.
    // Returns false if the file cannot be opened or no geometry was produced.
    bool load(const std::string& objPath,
              const std::vector<std::string>& excludeMaterials = {},
              bool useFileNormals = false);

    // Upload every parsed group to the GPU. Requires an active OpenGL context
    // and a fully initialised Renderer (the basic shader program must exist).
    void upload();

    // Draw all groups with the supplied model transform. Each group is drawn
    // with its own diffuse colour read from the material library. Requires an
    // initialised Renderer (the basic shader program must be bound).
    void render(Renderer& renderer, const glm::mat4& model) const;

    // Draws every group, painting the groups flagged as body panels with
    // bodyColor (groups classified by classifyVehicleMaterials()). `wheelRoll`
    // (radians) spins the groups split off by splitWheels() about their own
    // axle and `steer` (radians) turns the front pair.
    void render(Renderer& renderer, const glm::mat4& model,
                const glm::vec3& bodyColor, float wheelRoll = 0.0f,
                float steer = 0.0f) const;

    // ------- vehicle assets -------------------------------------------------
    // Showroom car .obj files often ship without their .mtl library, so the
    // colours have to be reconstructed from the material *names*
    // ("4-glass", "Tire", "6-steel", "2-Red", ...). Unrecognised groups are
    // treated as painted body panels and take the per-vehicle colour passed to
    // render(). Must be called after load().
    void classifyVehicleMaterials();

    // Re-orients the model into the simulation car frame (+X forward, +Y up,
    // +Z right), uniformly scales it so the body length equals targetLength
    // metres, centres it on the origin in X/Z and rests it on the ground plane
    // (lowest point at y = 0). Must be called after load(), before upload().
    // Also splits the four road wheels into their own groups (see splitWheels)
    // so they can be spun at render time.
    bool normaliseVehicle(float targetLength);

    // Detects the four road wheels of a car mesh (welded-position connected
    // components classified by a roundness / thinness / lowness heuristic) and
    // re-partitions them into dedicated groups that carry their own axle pivot.
    // Must be called after the vertices are in the simulation car frame, i.e.
    // from normaliseVehicle(). Returns false (leaving the groups untouched)
    // when four wheels cannot be identified with confidence.
    bool splitWheels();

    void destroy();

    bool loaded() const { return loaded_; }
    bool uploaded() const { return uploaded_; }
    glm::vec3 boundingBoxMin() const { return bboxMin_; }
    glm::vec3 boundingBoxMax() const { return bboxMax_; }
    glm::vec3 boundingBoxSize() const { return bboxMax_ - bboxMin_; }
    std::size_t groupCount() const { return groups_.size(); }

private:
    struct Material {
        glm::vec3 diffuse{0.8f, 0.8f, 0.8f};
        bool defined = false;
    };

    struct Group {
        car::Mesh mesh;
        GpuMesh gpu;
        std::string materialName;          // OBJ `usemtl` name this group came from.
        glm::vec3 color{0.8f, 0.8f, 0.8f};
        bool hasColor = false;
        bool useBodyColor = false;         // painted panel -> per-vehicle colour
        // Road-wheel group produced by splitWheels(): it spins about the axle
        // through `wheelPivot` (local Z axis) and, when front, steers about the
        // vertical axis through the same point.
        bool isWheel = false;
        bool wheelFront = false;
        glm::vec3 wheelPivot{0.0f};

        Group() = default;
        Group(Group&&) = default;
        Group& operator=(Group&&) = default;
        Group(const Group&) = delete;
        Group& operator=(const Group&) = delete;
    };

    bool loadMaterials(const std::string& mtlPath);
    void beginGroup(const std::string& materialName);
    void addTriangle(unsigned i0, unsigned i1, unsigned i2,
                     int n0 = -1, int n1 = -1, int n2 = -1);
    void computeNormals();
    void recomputeBounds();
    bool isExcluded(const std::string& materialName) const;

    static std::string lower(const std::string& text);
    // Local transform that spins / steers a wheel group about its own pivot.
    static glm::mat4 wheelTransform(const Group& group, float wheelRoll, float steer);
    // Role colour for a vehicle material name; sets useBodyColor when the group
    // should instead be painted with the per-vehicle body colour.
    static glm::vec3 vehicleRoleColor(const std::string& materialName, bool& useBodyColor);

    // Raw per-vertex positions (OBJ indices are 1-based into this vector).
    std::vector<glm::vec3> positions_;
    // Raw per-vertex normals from the `vn` records (1-based indices too).
    std::vector<glm::vec3> fileNormals_;
    // Accumulated per-vertex normals (smooth shading), indexed like positions_.
    std::vector<glm::vec3> vertexNormals_;
    // Use the file's `vn` normals instead of flat face normals.
    bool useFileNormals_ = false;
    // Material name -> diffuse colour.
    std::unordered_map<std::string, Material> materials_;
    // Material names whose faces are dropped during parsing.
    std::vector<std::string> excludeMaterials_;
    // One mesh per material group.
    std::vector<std::unique_ptr<Group>> groups_;
    // Index of the group currently receiving faces (-1 when none active).
    int currentGroupIndex_ = -1;
    // True while the active material is in the exclude list.
    bool currentExcluded_ = false;

    glm::vec3 bboxMin_{0.0f};
    glm::vec3 bboxMax_{0.0f};
    bool bboxValid_ = false;

    bool loaded_ = false;
    bool uploaded_ = false;
};

inline bool ObjModel::loadMaterials(const std::string& mtlPath) {
    std::ifstream file(mtlPath);
    if (!file.is_open()) {
        std::fprintf(stderr, "ObjModel: could not open material library '%s'\n",
                     mtlPath.c_str());
        return false;
    }

    std::string line;
    std::string currentName;
    while (std::getline(file, line)) {
        // Strip a trailing carriage return (Windows line endings).
        if (!line.empty() && line.back() == '\r') line.pop_back();

        std::istringstream ss(line);
        std::string token;
        if (!(ss >> token)) continue;

        if (token == "newmtl") {
            ss >> currentName;
            materials_[currentName] = Material{};
        } else if (token == "Kd" && !currentName.empty()) {
            float r = 0.8f, g = 0.8f, b = 0.8f;
            ss >> r >> g >> b;
            materials_[currentName].diffuse = glm::vec3(r, g, b);
            materials_[currentName].defined = true;
        }
        // Ka, Ks, Ns, d and texture maps are intentionally ignored: the basic
        // renderer only needs a single diffuse colour per group.
    }
    return true;
}

inline bool ObjModel::isExcluded(const std::string& materialName) const {
    for (const auto& name : excludeMaterials_) {
        if (name == materialName) return true;
    }
    return false;
}

inline void ObjModel::beginGroup(const std::string& materialName) {
    currentExcluded_ = isExcluded(materialName);
    if (currentExcluded_) {
        currentGroupIndex_ = -1;
        return;
    }
    auto group = std::make_unique<Group>();
    group->materialName = materialName;
    auto it = materials_.find(materialName);
    if (it != materials_.end() && it->second.defined) {
        group->color = it->second.diffuse;
        group->hasColor = true;
    }
    groups_.push_back(std::move(group));
    currentGroupIndex_ = static_cast<int>(groups_.size()) - 1;
}

inline void ObjModel::addTriangle(unsigned i0, unsigned i1, unsigned i2,
                                  int n0, int n1, int n2) {
    if (currentExcluded_) return;
    if (currentGroupIndex_ < 0) {
        // Faces declared before any usemtl get a default group.
        beginGroup("");
    }
    Group& group = *groups_[static_cast<std::size_t>(currentGroupIndex_)];
    car::Mesh& mesh = group.mesh;

    const unsigned base = static_cast<unsigned>(mesh.v.size());
    const std::array<unsigned, 3> positionIndices = {i0, i1, i2};
    const std::array<int, 3> normalIndices = {n0, n1, n2};
    const glm::vec3& p0 = positions_[i0];
    const glm::vec3& p1 = positions_[i1];
    const glm::vec3& p2 = positions_[i2];
    const glm::vec3 cross = glm::cross(p1 - p0, p2 - p0);
    const float crossLength = glm::length(cross);
    const glm::vec3 faceNormal =
        crossLength > 1e-12f ? cross / crossLength : glm::vec3(0.0f, 1.0f, 0.0f);

    for (std::size_t k = 0; k < positionIndices.size(); ++k) {
        const unsigned idx = positionIndices[k];
        car::Vertex v{};
        v.p = positions_[idx];
        v.n = faceNormal;
        // Prefer the file's own vertex normal (smooth car bodies); fall back to
        // the flat face normal when the model has no `vn` data.
        const int normalIndex = normalIndices[k];
        if (useFileNormals_ && normalIndex >= 0 &&
            static_cast<std::size_t>(normalIndex) < fileNormals_.size()) {
            const glm::vec3& fileNormal = fileNormals_[static_cast<std::size_t>(normalIndex)];
            const float len = glm::length(fileNormal);
            if (len > 1e-9f) v.n = fileNormal / len;
        }
        v.uv = glm::vec2(0.0f);
        v.mat = 0.0f; // BODY channel -> renderer uses uColor for the group.
        mesh.v.push_back(v);
        // Accumulate the face normal into the shared-vertex normal for later
        // smoothing (keeps hard edges at material boundaries because each
        // group has its own vertex list).
        if (idx < vertexNormals_.size()) {
            vertexNormals_[idx] += faceNormal;
        }
    }
    mesh.i.push_back(base);
    mesh.i.push_back(base + 1);
    mesh.i.push_back(base + 2);
}

inline void ObjModel::computeNormals() {
    // Normalize the per-position accumulated normals. Groups already copied
    // face normals per vertex, so this is only useful for callers that want a
    // smoothed lookup; the mesh vertices retain flat face normals which gives
    // the stylised building a clean faceted look.
    for (auto& n : vertexNormals_) {
        const float len = glm::length(n);
        if (len > 1e-9f) n /= len;
    }
}

inline bool ObjModel::load(const std::string& objPath,
                           const std::vector<std::string>& excludeMaterials,
                           bool useFileNormals) {
    destroy();
    excludeMaterials_ = excludeMaterials;
    useFileNormals_ = useFileNormals;

    std::ifstream file(objPath);
    if (!file.is_open()) {
        std::fprintf(stderr, "ObjModel: could not open '%s'\n", objPath.c_str());
        return false;
    }

    // Resolve the .mtl path relative to the .obj directory.
    const std::size_t slash = objPath.find_last_of("/\\");
    const std::string directory =
        (slash == std::string::npos) ? std::string() : objPath.substr(0, slash + 1);

    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        std::istringstream ss(line);
        std::string token;
        if (!(ss >> token)) continue;

        if (token == "mtllib") {
            std::string mtlName;
            ss >> mtlName;
            loadMaterials(directory + mtlName);
        } else if (token == "v") {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            ss >> x >> y >> z;
            const glm::vec3 p(x, y, z);
            positions_.push_back(p);
            vertexNormals_.emplace_back(0.0f);

        } else if (token == "vn") {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            ss >> x >> y >> z;
            fileNormals_.emplace_back(x, y, z);

        } else if (token == "usemtl") {
            std::string materialName;
            ss >> materialName;
            beginGroup(materialName);
        } else if (token == "f") {
            // Collect vertex / normal indices. Supports "v", "v/vt", "v//vn"
            // and "v/vt/vn". Negative (relative) indices are handled as well.
            std::vector<unsigned> facePositions;
            std::vector<int> faceNormals;
            std::string field;
            while (ss >> field) {
                const std::size_t firstSlash = field.find('/');
                const std::string vStr =
                    (firstSlash == std::string::npos) ? field : field.substr(0, firstSlash);
                int vIdx = std::stoi(vStr);
                if (vIdx < 0) {
                    vIdx += static_cast<int>(positions_.size()) + 1;
                }
                facePositions.push_back(static_cast<unsigned>(vIdx - 1));

                int nIdx = -1;
                const std::size_t secondSlash =
                    (firstSlash == std::string::npos) ? std::string::npos
                                                      : field.find('/', firstSlash + 1);
                if (secondSlash != std::string::npos) {
                    const std::string nStr = field.substr(secondSlash + 1);
                    if (!nStr.empty()) {
                        nIdx = std::stoi(nStr);
                        if (nIdx < 0) {
                            nIdx += static_cast<int>(fileNormals_.size()) + 1;
                        }
                        nIdx -= 1;
                    }
                }
                faceNormals.push_back(nIdx);
            }
            // Fan-triangulate polygons with more than three vertices.
            const bool haveNormals = faceNormals.size() == facePositions.size();
            for (std::size_t k = 1; k + 1 < facePositions.size(); ++k) {
                addTriangle(facePositions[0], facePositions[k], facePositions[k + 1],
                            haveNormals ? faceNormals[0] : -1,
                            haveNormals ? faceNormals[k] : -1,
                            haveNormals ? faceNormals[k + 1] : -1);
            }
        }
        // 'g', 'o', 'vt', 's', 'l' and comments are intentionally ignored:
        // geometry is grouped by material, which is all the renderer needs.
    }

    computeNormals();

    loaded_ = !groups_.empty();
    if (!loaded_) {
        std::fprintf(stderr, "ObjModel: no geometry parsed from '%s'\n",
                     objPath.c_str());
    }
    return loaded_;
}

inline void ObjModel::upload() {
    if (!loaded_) return;
    for (auto& group : groups_) {
        group->gpu.upload(group->mesh);
    }
    uploaded_ = true;
}

inline void ObjModel::render(Renderer& renderer, const glm::mat4& model) const {
    if (!uploaded_) return;
    for (const auto& group : groups_) {
        if (group->gpu.indexCount() == 0) continue;
        // The basic shader multiplies the per-group diffuse colour by the
        // lighting term. Groups without an explicit Kd fall back to mid-grey.
        const glm::vec3 color = group->hasColor ? group->color : glm::vec3(0.7f);
        const glm::mat4 partModel =
            group->isWheel ? model * wheelTransform(*group, 0.0f, 0.0f) : model;
        renderer.draw(group->gpu, partModel, color);
    }
}

inline void ObjModel::render(Renderer& renderer, const glm::mat4& model,
                             const glm::vec3& bodyColor, float wheelRoll,
                             float steer) const {
    if (!uploaded_) return;
    for (const auto& group : groups_) {
        if (group->gpu.indexCount() == 0) continue;
        // Painted panels (flagged by classifyVehicleMaterials) take the
        // per-vehicle colour; everything else keeps its material role colour.
        const glm::vec3 color = group->useBodyColor
            ? bodyColor
            : (group->hasColor ? group->color : glm::vec3(0.7f));
        const glm::mat4 partModel =
            group->isWheel ? model * wheelTransform(*group, wheelRoll, steer) : model;
        renderer.draw(group->gpu, partModel, color);
    }
}

inline glm::mat4 ObjModel::wheelTransform(const Group& group, float wheelRoll,
                                          float steer) {
    const glm::vec3& pivot = group.wheelPivot;
    glm::mat4 m = glm::translate(glm::mat4(1.0f), pivot);
    if (group.wheelFront && steer != 0.0f) {
        m = glm::rotate(m, steer, glm::vec3(0.0f, 1.0f, 0.0f));
    }
    m = glm::rotate(m, -wheelRoll, glm::vec3(0.0f, 0.0f, 1.0f));
    m = glm::translate(m, -pivot);
    return m;
}

inline void ObjModel::recomputeBounds() {
    bboxMin_ = glm::vec3(0.0f);
    bboxMax_ = glm::vec3(0.0f);
    bboxValid_ = false;
    for (const auto& group : groups_) {
        for (const car::Vertex& v : group->mesh.v) {
            if (!bboxValid_) {
                bboxMin_ = bboxMax_ = v.p;
                bboxValid_ = true;
            } else {
                bboxMin_ = glm::min(bboxMin_, v.p);
                bboxMax_ = glm::max(bboxMax_, v.p);
            }
        }
    }
}

inline std::string ObjModel::lower(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline glm::vec3 ObjModel::vehicleRoleColor(const std::string& materialName,
                                            bool& useBodyColor) {
    useBodyColor = false;
    const std::string name = lower(materialName);

    if (name.find("glass") != std::string::npos) {
        return glm::vec3(0.34f, 0.40f, 0.46f);   // glazing
    }
    if (name.find("tire") != std::string::npos || name.find("tyre") != std::string::npos) {
        return glm::vec3(0.05f, 0.05f, 0.055f);  // rubber
    }
    if (name.find("steel") != std::string::npos || name.find("chrome") != std::string::npos) {
        return glm::vec3(0.62f, 0.64f, 0.67f);   // bright metal
    }
    if (name.find("light") != std::string::npos || name.find("lamp") != std::string::npos) {
        return glm::vec3(0.98f, 0.88f, 0.66f);   // lamps
    }
    if (name.find("black-t") != std::string::npos) {
        return glm::vec3(0.05f, 0.05f, 0.055f);  // black trim
    }
    if (name.find("red") != std::string::npos) {
        return glm::vec3(0.60f, 0.09f, 0.09f);   // red accents
    }
    // Everything else ("...BodySG", "Material.001", "5.001", lower-case
    // "black" shells, ...) is a painted panel: it takes the per-vehicle colour
    // so the whole fleet stays varied, matching the reference showroom.
    useBodyColor = true;
    return glm::vec3(0.70f, 0.70f, 0.70f);
}

inline void ObjModel::classifyVehicleMaterials() {
    for (auto& group : groups_) {
        bool useBodyColor = false;
        const glm::vec3 color = vehicleRoleColor(group->materialName, useBodyColor);
        group->color = color;
        group->hasColor = true;
        group->useBodyColor = useBodyColor;
    }
}

inline bool ObjModel::normaliseVehicle(float targetLength) {
    if (groups_.empty()) return false;

    // Raw bounds of the showroom mesh.
    glm::vec3 bmin(1e30f);
    glm::vec3 bmax(-1e30f);
    bool any = false;
    for (const auto& group : groups_) {
        for (const car::Vertex& v : group->mesh.v) {
            if (!any) {
                bmin = bmax = v.p;
                any = true;
            } else {
                bmin = glm::min(bmin, v.p);
                bmax = glm::max(bmax, v.p);
            }
        }
    }
    if (!any) return false;

    // The showroom OBJ files run their length along Z with the nose towards +Z
    // (the cabin/roof always sits behind the centre). Rotate +90 deg about Y so
    // +Z (forward) becomes the simulation's +X. Under that rotation
    // (x, y, z) -> (z, y, -x).
    const float lengthZ = bmax.z - bmin.z;
    if (lengthZ <= 1e-6f) return false;
    const float scale = targetLength / lengthZ;

    const float rotatedMinX = bmin.z;
    const float rotatedMaxX = bmax.z;
    const float rotatedMinZ = -bmax.x;
    const float rotatedMaxZ = -bmin.x;

    const float offsetX = -scale * 0.5f * (rotatedMinX + rotatedMaxX);
    const float offsetY = -scale * bmin.y;   // rest the wheels on the ground
    const float offsetZ = -scale * 0.5f * (rotatedMinZ + rotatedMaxZ);
    const glm::vec3 offset(offsetX, offsetY, offsetZ);

    for (auto& group : groups_) {
        for (car::Vertex& v : group->mesh.v) {
            const glm::vec3 p = v.p;
            v.p = glm::vec3(p.z, p.y, -p.x) * scale + offset;

            const glm::vec3 n(v.n.z, v.n.y, -v.n.x);
            const float len = glm::length(n);
            v.n = len > 1e-9f ? n / len : glm::vec3(0.0f, 1.0f, 0.0f);
        }
    }

    recomputeBounds();
    splitWheels();
    return true;
}

inline bool ObjModel::splitWheels() {
    if (groups_.empty()) return false;

    // ---- weld duplicated vertices by quantised position ---------------------
    // Showroom meshes rarely share vertices between faces, so the raw triangle
    // soup has to be welded before connected components mean anything.
    std::unordered_map<long long, std::vector<int>> buckets;
    std::vector<glm::vec3> canonPos;
    std::vector<std::vector<int>> canonIndex(groups_.size());
    const auto key = [](float v) { return std::llround(v * 1e4f); };
    for (std::size_t g = 0; g < groups_.size(); ++g) {
        const std::vector<car::Vertex>& verts = groups_[g]->mesh.v;
        canonIndex[g].resize(verts.size(), -1);
        for (std::size_t vi = 0; vi < verts.size(); ++vi) {
            const glm::vec3& p = verts[vi].p;
            const long long kx = key(p.x), ky = key(p.y), kz = key(p.z);
            const long long h = kx * 73856093LL ^ ky * 19349663LL ^ kz * 83492791LL;
            int found = -1;
            for (int cid : buckets[h]) {
                const glm::vec3& c = canonPos[static_cast<std::size_t>(cid)];
                if (key(c.x) == kx && key(c.y) == ky && key(c.z) == kz) {
                    found = cid;
                    break;
                }
            }
            if (found < 0) {
                found = static_cast<int>(canonPos.size());
                canonPos.push_back(p);
                buckets[h].push_back(found);
            }
            canonIndex[g][vi] = found;
        }
    }
    buckets.clear();

    // ---- union-find over the welded vertices -------------------------------
    std::vector<int> parent(canonPos.size());
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
    std::function<int(int)> find = [&](int a) {
        while (parent[a] != a) {
            parent[a] = parent[parent[a]];
            a = parent[a];
        }
        return a;
    };
    for (std::size_t g = 0; g < groups_.size(); ++g) {
        const car::Mesh& mesh = groups_[g]->mesh;
        for (std::size_t t = 0; t + 2 < mesh.i.size(); t += 3) {
            const int a = find(canonIndex[g][mesh.i[t]]);
            const int b = find(canonIndex[g][mesh.i[t + 1]]);
            const int c = find(canonIndex[g][mesh.i[t + 2]]);
            parent[a] = b;
            parent[b] = c;
        }
    }

    // ---- component bounds and whole-car bounds -----------------------------
    struct Bounds {
        glm::vec3 mn{1e30f};
        glm::vec3 mx{-1e30f};
    };
    std::unordered_map<int, Bounds> comps;
    glm::vec3 gmn(1e30f), gmx(-1e30f);
    for (std::size_t i = 0; i < canonPos.size(); ++i) {
        const glm::vec3& p = canonPos[i];
        Bounds& b = comps[find(static_cast<int>(i))];
        b.mn = glm::min(b.mn, p);
        b.mx = glm::max(b.mx, p);
        gmn = glm::min(gmn, p);
        gmx = glm::max(gmx, p);
    }
    const glm::vec3 gsize = gmx - gmn;
    if (gsize.x <= 1e-5f || gsize.y <= 1e-5f || gsize.z <= 1e-5f) return false;
    const glm::vec3 gcenter = 0.5f * (gmn + gmx);

    // ---- classify: a wheel is round in the length/height plane, thin along
    // the axle (Z), sits low and is small relative to the car ----------------
    std::unordered_map<int, int> compWheel;
    for (const auto& kv : comps) {
        const glm::vec3 s = kv.second.mx - kv.second.mn;
        const float spanFwd = s.x, spanUp = s.y, spanLat = s.z;
        const float roundSpan = std::max(spanFwd, spanUp);
        const bool round = std::fabs(spanFwd - spanUp) < 0.22f * roundSpan;
        const bool thin = spanLat < 0.65f * roundSpan;
        const bool low = kv.second.mn.y < gmn.y + 0.30f * gsize.y;
        const bool small = roundSpan < 0.35f * gsize.x;
        const bool big = roundSpan > 0.12f * gsize.y;
        int wheel = -1;
        if (round && thin && low && small && big) {
            const glm::vec3 c = 0.5f * (kv.second.mn + kv.second.mx);
            wheel = (c.x > gcenter.x ? 0 : 2) + (c.z > gcenter.z ? 0 : 1);
        }
        compWheel[kv.first] = wheel;
    }

    // ---- axle pivot per wheel: centroid of its own vertices ----------------
    std::array<glm::dvec3, 4> pivotSum{};
    std::array<int, 4> pivotCount{};
    for (int& c : pivotCount) c = 0;
    for (std::size_t i = 0; i < canonPos.size(); ++i) {
        const auto it = compWheel.find(find(static_cast<int>(i)));
        if (it == compWheel.end() || it->second < 0) continue;
        pivotSum[static_cast<std::size_t>(it->second)] += glm::dvec3(canonPos[i]);
        ++pivotCount[static_cast<std::size_t>(it->second)];
    }
    std::size_t wheelVerts = 0;
    for (int c : pivotCount) {
        if (c == 0) return false;   // need all four wheels to be found
        wheelVerts += static_cast<std::size_t>(c);
    }
    if (wheelVerts * 5 > canonPos.size() * 3) return false;  // implausible split
    std::array<glm::vec3, 4> pivots;
    for (int w = 0; w < 4; ++w) {
        pivots[static_cast<std::size_t>(w)] =
            glm::vec3(pivotSum[static_cast<std::size_t>(w)] /
                      static_cast<double>(pivotCount[static_cast<std::size_t>(w)]));
    }

    // ---- re-partition: body triangles stay put, wheel triangles move to new
    // dedicated groups that carry the shared axle pivot ----------------------
    std::vector<std::unique_ptr<Group>> wheelGroups;
    for (std::size_t g = 0; g < groups_.size(); ++g) {
        Group& src = *groups_[g];
        const car::Mesh& mesh = src.mesh;
        car::Mesh bodyMesh;
        std::array<car::Mesh, 4> wheelMesh;
        for (std::size_t t = 0; t + 2 < mesh.i.size(); t += 3) {
            const auto it = compWheel.find(find(canonIndex[g][mesh.i[t]]));
            const int w = (it == compWheel.end()) ? -1 : it->second;
            car::Mesh& dst = (w < 0) ? bodyMesh : wheelMesh[static_cast<std::size_t>(w)];
            const unsigned base = static_cast<unsigned>(dst.v.size());
            for (int k = 0; k < 3; ++k) dst.v.push_back(mesh.v[mesh.i[t + static_cast<std::size_t>(k)]]);
            dst.i.push_back(base);
            dst.i.push_back(base + 1);
            dst.i.push_back(base + 2);
        }
        src.mesh = std::move(bodyMesh);
        for (int w = 0; w < 4; ++w) {
            if (wheelMesh[static_cast<std::size_t>(w)].i.empty()) continue;
            auto group = std::make_unique<Group>();
            group->materialName = src.materialName;
            group->color = src.color;
            group->hasColor = src.hasColor;
            group->useBodyColor = src.useBodyColor;
            group->isWheel = true;
            group->wheelFront = (w < 2);
            group->wheelPivot = pivots[static_cast<std::size_t>(w)];
            group->mesh = std::move(wheelMesh[static_cast<std::size_t>(w)]);
            wheelGroups.push_back(std::move(group));
        }
    }
    for (auto& group : wheelGroups) groups_.push_back(std::move(group));
    return true;
}

inline void ObjModel::destroy() {
    for (auto& group : groups_) {
        group->gpu.destroy();
    }
    groups_.clear();
    positions_.clear();
    fileNormals_.clear();
    vertexNormals_.clear();
    materials_.clear();
    excludeMaterials_.clear();
    currentGroupIndex_ = -1;
    currentExcluded_ = false;
    useFileNormals_ = false;
    bboxMin_ = glm::vec3(0.0f);
    bboxMax_ = glm::vec3(0.0f);
    bboxValid_ = false;
    loaded_ = false;
    uploaded_ = false;
}
