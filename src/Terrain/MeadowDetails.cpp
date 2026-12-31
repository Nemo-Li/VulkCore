#include "vulkcore/Terrain/MeadowDetails.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace VulkCore {
namespace {
using glm::vec2;
using glm::vec3;
using glm::vec4;
using glm::mat4;
constexpr float tileWidth = 60.0f;
constexpr float anchorWidth = 8.0f;
constexpr float reach = 84.0f; // Includes half an anchor diagonal beyond the last fade.
constexpr vec3 up{0, 1, 0};

vec2 xz(vec3 p) { return {p.x, p.z}; }
float distanceToBox(vec2 eye, vec2 lo, vec2 hi) {
    return glm::distance(eye, glm::clamp(eye, lo, hi));
}

// A tile needs only its coordinate, never the order in which cameras visit it.
float randomUnit(std::uint32_t seed) {
    seed = (seed ^ (seed >> 16)) * 0x7feb352du;
    seed = (seed ^ (seed >> 15)) * 0x846ca68bu;
    return float((seed ^ (seed >> 16)) >> 8) / 16777216.0f;
}

struct Ground {
    float y, grass, verge;
    vec3 normal;
};
std::optional<Ground> surfaceAt(const TerrainScene& terrain, vec2 point, float radius) {
    const auto grass = terrain.grassAtWorld(point);
    if (!grass || grass->height < 0.14f || terrain.roadContains(point)) return {};
    const auto road = terrain.roadInfoAtWorld(point);
    if (road.valid && road.edgeDistance < radius * 0.8f) return {};
    const auto y = terrain.renderedHeightAtWorld(point);
    if (!y) return {};
    const auto water = terrain.waterHeightAtWorld(point);
    if (water && *water + 0.05f >= *y) return {};
    // A finite footprint follows the rendered triangles, including tile borders.
    const float step = std::max(0.25f, radius);
    const auto slope = [&](vec2 axis) -> std::optional<float> {
        const auto side = point + axis * step;
        const auto h = terrain.renderedHeightAtWorld(side);
        if (!h || (radius > 0.2f && terrain.roadContains(side))) return {};
        return (*y - *h) / step;
    };
    const auto a = slope({1, 0}), b = slope({0, 1});
    if (!a || !b) return {};
    const auto normal = glm::normalize(vec3(*a, 1, *b));
    if (normal.y < 0.84f) return {};
    return Ground{*y, grass->height, road.valid ? glm::smoothstep(0.82f, 1.95f, road.normalized) : 1.0f, normal};
}
} // namespace

MeshData MeadowDetails::load(const Meadow& recipe, vec2 spawn) {
    *this = {};
    origin_ = spawn - vec2(0, 14);
    seed_ = recipe.seed;
    auto mesh = recipe.detailPrototypes();
    for (std::size_t i = 0; i < mesh.parts.size(); ++i) {
        const auto& part = mesh.parts[i];
        const auto& shader = mesh.materials[part.materialIndex].shaderConfiguration.shader(ShaderStage::Vertex);
        const auto records = std::span(mesh.vertices).subspan(part.instances.first, part.instances.count);
        if (shader == "field_rock.vert") {
            rockParts_.insert(i);
            for (const auto& record : records) {
                mat4 pose;
                std::memcpy(&pose, &record, sizeof(pose));
                const float height = record.boneWeights.x;
                const float radius = std::max(height, glm::length(vec3(pose[0])));
                stones_.push_back({i, pose, radius, height});
            }
        } else if (shader == "field_flowers.vert") {
            petals_ = i;
            for (const auto& record : records) {
                Flower flower;
                static_assert(sizeof(flower) == 32);
                std::memcpy(&flower, &record, sizeof(flower));
                flowers_.push_back(flower);
            }
        } else if (shader == "field_discs.vert") {
            discs_ = i;
        } else if (shader == "field_birds.vert") {
            flock_ = i;
            birds_.assign(records.begin(), records.end());
        } else if (shader == "field_drift.vert") {
            drift_ = i;
            particles_.assign(records.begin(), records.end());
            for (auto& particle : particles_) particle.color = vec4(0); // no parent tree
        } else if (shader == "field_wings.vert" || shader == "field_glints.vert") {
            const bool wings = shader == "field_wings.vert";
            (wings ? wings_ : glints_) = i;
            // Baked wings and trails carry a copy of the actual flower record.
            // Associate once, before terrain projection and patch rotation.
            for (const auto& record : records) {
                if (!wings && record.boneWeights.x < 1.5f) continue; // initial growth sparks
                std::array<vec4, 4> lanes;
                std::memcpy(lanes.data(), &record, sizeof(lanes));
                const auto seat = std::find_if(flowers_.begin(), flowers_.end(), [&](const Flower& f) {
                    return f.root == lanes[2] && f.form == lanes[3];
                });
                if (seat == flowers_.end()) throw std::runtime_error("Missing meadow butterfly perch");
                auto& butterfly = visitors_[seat - flowers_.begin()];
                butterfly.seed = lanes[0].w;
                butterfly.way = lanes[1];
                if (!wings) butterfly.glints.push_back(record.boneWeights);
            }
        }
    }
    if (stones_.empty() || flowers_.empty() || !petals_ || !discs_ || !wings_ ||
        !glints_ || !flock_ || !drift_ || visitors_.empty())
        throw std::runtime_error("Incomplete meadow detail prototypes");
    shrubs_ = MeadowTrees::appendShrubPrototypes(mesh, recipe);
    return mesh;
}

void MeadowDetails::setTrees(std::span<const TerrainDetailTree> trees) {
    trees_.assign(trees.begin(), trees.end());
    playerAnchor_.reset();
    tiles_.clear();
    anchor_.reset();
}

void MeadowDetails::scatter(const TerrainScene& terrain, Key key, Tile& tile, bool solidsOnly) const {
    const vec2 center = origin_ + vec2(key.first, key.second) * tileWidth;
    const auto seed = seed_ ^ std::uint32_t(key.first) * 0x9e3779b9u ^ std::uint32_t(key.second) * 0x85ebca6bu;
    const bool opening = key == Key{};
    const float turn = opening ? 0.0f : randomUnit(seed) * 6.2831853f;
    const mat4 spin = glm::rotate(mat4(1), turn, up);
    const auto inside = [&](vec2 p) {
        const auto d = p - center;
        return d.x >= -30 && d.x < 30 && d.y >= -30 && d.y < 30;
    };
    // Rotate whole groups. Low frequency displacement bends the outer thickets
    // without breaking up the mixed flower clumps or the scree around each rock.
    const auto place = [&](vec2 p) {
        const vec2 q = xz(spin * vec4(p.x, 0, p.y, 0));
        const vec2 phase = center * 0.12f;
        const float drift = opening ? glm::smoothstep(18.f, 29.f, glm::length(p)) : 1.0f;
        return center + q + glm::sin(vec2(q.y, q.x) * 0.17f + phase) * (drift * 3.2f);
    };
    std::vector<vec2> roots;
    for (const auto& tree : trees_) {
        if (glm::distance(xz(tree.root), center) < 48) roots.push_back(xz(tree.root));
    }
    const auto atTrunk = [&](vec2 p, float r) {
        return std::any_of(roots.begin(), roots.end(), [&](vec2 t) { return glm::distance(p, t) < r + 0.36f; });
    };

    // Keep the prototype's individual rock profiles, dimensions and scatter.
    // Reduce the work per draw by grouping by mesh, then by a local spatial bin.
    struct Batch {
        std::vector<Vertex> instances;
        TerrainChunkBounds bounds{vec3(std::numeric_limits<float>::max()), vec3(std::numeric_limits<float>::lowest())};
        void add(const Vertex& record, vec3 p, float extent) {
            instances.push_back(record);
            bounds.minimum = glm::min(bounds.minimum, p - extent);
            bounds.maximum = glm::max(bounds.maximum, p + extent);
        }
    };
    std::map<std::pair<std::size_t, int>, Batch> groups;
    const auto bin = [&](vec2 p) {
        const auto cell = glm::ivec2(glm::floor((p - center + 30.0f) / 12.0f));
        return cell.x + 5 * cell.y;
    };
    // Only query the bucket beneath the root. Flower clumps can contain
    // hundreds of roots near a single rock.
    std::array<std::vector<vec3>, 100> obstacles;
    const auto bucket = [&](vec2 p) {
        return glm::clamp(glm::ivec2(glm::floor((p - center + tileWidth * 0.5f) / 6.f)), 0, 9);
    };
    const auto occupy = [&](vec2 p, float r) {
        const auto lo = bucket(p - (r + 1.0f)), hi = bucket(p + (r + 1.0f));
        for (int z = lo.y; z <= hi.y; ++z) {
            for (int x = lo.x; x <= hi.x; ++x) obstacles[x + z * 10].emplace_back(p, r);
        }
    };
    for (const auto& stone : stones_) {
        if (solidsOnly && stone.height < 0.16f) continue;
        const auto point = place(xz(stone.pose[3]));
        const float radius = stone.radius;
        if (!inside(point) || atTrunk(point, radius)) continue;
        const auto ground = surfaceAt(terrain, point, radius);
        if (!ground) continue;
        const auto n = ground->normal;
        const vec3 axis = glm::cross(up, n);
        auto pose = spin * stone.pose;
        if (glm::length(axis) > 0.001f)
            pose = glm::rotate(mat4(1), std::acos(n.y), glm::normalize(axis)) * pose;
        const vec3 foot(point.x, ground->y - 0.045f * radius, point.y);
        pose[3] = vec4(foot, 1);
        const vec4 rockFoot(stone.height, n.x / n.y, n.z / n.y, 1 - ground->verge);
        if (stone.height >= 0.16f) tile.solids.push_back({stone.part, pose, rockFoot});
        if (solidsOnly) continue;
        Vertex instance{};
        std::memcpy(&instance, &pose, sizeof(pose));
        instance.boneWeights = rockFoot;
        groups[{stone.part, stone.height < 0.20f ? bin(point) + 1 : 0}].add(instance, foot, radius * 2.4f);
        if (radius > 0.24f) occupy(point, radius);
    }
    if (solidsOnly) return;
    const auto occupied = [&](vec2 p, float radius) {
        const auto cell = bucket(p);
        const auto& neighbors = obstacles[cell.x + cell.y * 10];
        return std::any_of(neighbors.begin(), neighbors.end(), [&](vec3 item) {
            return glm::distance(p, vec2(item)) < item.z + radius;
        });
    };

    const auto bush = [&](const MeadowTrees::Shrub& shrub, vec2 point, float angle) {
        if (!inside(point) || atTrunk(point, 0.5f * shrub.radius) || occupied(point, 0.36f * shrub.radius)) return;
        const auto ground = surfaceAt(terrain, point, shrub.radius);
        if (!ground) return;
        const auto base = vec3(point.x, ground->y - 0.025f, point.y);
        const auto pose = glm::rotate(glm::translate(mat4(1), base), angle, up);
        const float r = shrub.radius * 1.45f + 0.6f;
        const TerrainChunkBounds bounds{{-r, -0.9f, -r}, {r, shrub.stems ? 3.4f : r, r}};
        tile.shrubs.push_back({shrub.leaves, bounds, pose});
        if (shrub.stems) tile.shrubs.push_back({*shrub.stems, bounds, pose});
        occupy(point, shrub.radius * 0.58f);
    };
    for (const auto& shrub : shrubs_) bush(shrub, place(shrub.center), turn);
    // The actual forest and editor trees need their own short understory arcs.
    for (const auto& tree : trees_) {
        const vec2 root = xz(tree.root);
        if (glm::distance(root, center) > 46.0f) continue;
        const float start = randomUnit(std::uint32_t(std::abs(root.x * 533 + root.y * 990))) * 6.28f;
        for (int i = 0; i < 5; ++i) {
            const float a = start + i * 0.62f;
            const auto& shrub = shrubs_[i % shrubs_.size()];
            const float d = std::clamp(tree.radius * 0.5f, 1.0f, 1.95f) + 0.28f * std::sin(i * 5.3f);
            bush(shrub, root + vec2(std::cos(a), std::sin(a)) * d, a);
        }
    }
    const auto bloom = [&](const Flower& flower, vec2 point, const Butterfly* butterfly = nullptr) {
        if (!inside(point) || occupied(point, 0.04f) || atTrunk(point, 0)) return;
        const auto ground = surfaceAt(terrain, point, 0.045f);
        if (!ground) return;
        auto sample = flower;
        sample.root.x = point.x;
        sample.root.y = point.y;
        sample.form.z += turn;
        Vertex instance{};
        std::memcpy(&instance, &sample, sizeof(sample));
        // Location 9 carries the actual surface and blade map into both LODs.
        instance.color = vec4(ground->y, ground->grass, ground->verge, 1);
        const vec3 base(point.x, ground->y, point.y);
        groups[{discs_, bin(point)}].add(instance, base, 1.65f);
        if (!butterfly) return;
        // Rejected or submerged flowers never get visitors. Use the same
        // root, stem and blade-map sample as the rendered flower in both passes.
        const float phase = opening ? butterfly->seed : glm::fract(butterfly->seed + randomUnit(seed + 23));
        const std::array lanes{vec4(vec3(instance.color), phase), butterfly->way, sample.root, sample.form};
        std::memcpy(&instance, lanes.data(), sizeof(lanes));
        const float extent = 2.5f * butterfly->way.x + 2.6f;
        groups[{wings_, 0}].add(instance, base, extent);
        for (auto glint : butterfly->glints) {
            instance.boneWeights = glint;
            groups[{glints_, 0}].add(instance, base, extent + 0.5f);
        }
    };
    for (std::size_t i = 0; i < flowers_.size(); ++i) {
        const auto& flower = flowers_[i];
        vec2 point(flower.root);
        // Fit the near banks of the trail around the third-person approach.
        const float near = glm::smoothstep(10.f, 15.f, point.y) * (1 - glm::smoothstep(4.f, 9.f, std::abs(point.x)));
        point.x *= 1.0f - near * 0.22f;
        point.y += 1.6f * near;
        const auto visitor = visitors_.find(i);
        bloom(flower, place(point), visitor == visitors_.end() ? nullptr : &visitor->second);
    }
    // A road can cut across any part of the field. Replant small patches along
    // its actual shoulder, leaving intermittent bare verges and the track clear.
    if (terrain.hasRoadLayout()) {
        for (int i = 0; i < 20 * 20; ++i) {
            const auto roll = seed + 104729u * (i + 1);
            if (randomUnit(roll) > 0.62f) continue;
            const vec2 at = center - 30.f + (vec2(i % 20, i / 20) + 0.5f) * 3.f;
            const auto road = terrain.roadInfoAtWorld(at);
            if (!road.valid || road.edgeDistance < 0.35f || road.edgeDistance > 3.15f) continue;
            const int count = 20 + int(randomUnit(roll + 1) * 22);
            const auto first = std::size_t(randomUnit(roll + 2) * flowers_.size());
            for (int j = 0; j < count; ++j) {
                const auto& f = flowers_[(first + j) % flowers_.size()];
                const float a = 2.39996f * j + f.root.z * 0.75f;
                const float r = 1.48f * std::sqrt(randomUnit(roll + 3 + j));
                bloom(f, at + r * vec2(std::cos(a), std::sin(a)));
            }
        }
    }
    for (const auto& [group, batch] : groups) {
        const auto first = static_cast<std::uint32_t>(tile.instances.size());
        tile.instances.insert(tile.instances.end(), batch.instances.begin(), batch.instances.end());
        tile.batches.push_back({group.first, batch.bounds, mat4(1), {first, static_cast<std::uint32_t>(batch.instances.size())}});
    }
}

void MeadowDetails::cutStone(vec3 foot) {
    cutStones_.insert({foot.x,foot.y,foot.z});
    anchor_.reset();
    playerAnchor_.reset();
}

void MeadowDetails::restoreStones() {
    if (cutStones_.empty()) return;
    cutStones_.clear();
    anchor_.reset();
    playerAnchor_.reset();
}

// Collision follows the player even when a free camera is looking elsewhere.
bool MeadowDetails::updateColliders(const TerrainScene& terrain, vec2 player) {
    if (stones_.empty() || !std::isfinite(player.x) || !std::isfinite(player.y)) return false;
    const auto cell = glm::ivec2(glm::floor((player - origin_) / anchorWidth));
    const Key anchor{cell.x, cell.y};
    if (playerAnchor_ == anchor && collisionRevision_ == terrain.roadRevision()) return false;
    playerAnchor_ = anchor;
    collisionRevision_ = terrain.roadRevision();
    const vec2 center = origin_ + (vec2(cell) + 0.5f) * anchorWidth;
    const auto tileAt = glm::ivec2(glm::round((center - origin_) / tileWidth));
    colliders_.clear();
    constexpr float radius = 28.0f;
    for (int z = tileAt.y - 1; z <= tileAt.y + 1; ++z) {
        for (int x = tileAt.x - 1; x <= tileAt.x + 1; ++x) {
            const auto p = origin_ + vec2(x,z) * tileWidth;
            if (distanceToBox(center, p - tileWidth / 2, p + tileWidth / 2) > radius) continue;
            const auto found = tiles_.find({x,z});
            Tile local;
            const bool cached = found != tiles_.end() && roadRevision_ == collisionRevision_;
            if (!cached) scatter(terrain, {x,z}, local, true);
            for (const auto& prop : cached ? found->second.solids : local.solids) {
                const vec3 foot(prop.transform[3]);
                if (glm::distance(xz(foot), center) <= radius && !cutStones_.contains({foot.x,foot.y,foot.z}))
                    colliders_.push_back(prop);
            }
        }
    }
    return true;
}

void MeadowDetails::appendAir(const TerrainScene& terrain, vec2 center) {
    const auto datum = terrain.renderedHeightAtWorld(center);
    // Outside the mapped meadow there is no wind patch or flight population.
    driftSurface_ = {};
    if (!datum || (ranges_.empty() && !terrain.grassAtWorld(center))) return;
    // World-aligned samples overlap exactly when the camera crosses an anchor.
    // The first three scalars are the origin and inverse spacing (field_space.glsl).
    constexpr float half = 4 * anchorWidth;
    const vec2 corner = center - half;
    driftSurface_[0] = vec4(corner, 1.0f / anchorWidth, 0);
    float low = *datum, high = *datum;
    for (int i = 0; i < 81; ++i) {
        const vec2 p = corner + vec2(i % 9, i / 9) * anchorWidth;
        float h = terrain.renderedHeightAtWorld(p).value_or(*datum);
        if (const auto water = terrain.waterHeightAtWorld(p)) h = std::max(h, *water);
        driftSurface_[(i + 3) / 4][(i + 3) % 4] = h;
        low = std::min(low, h);
        high = std::max(high, h);
    }
    const auto start = static_cast<std::uint32_t>(instances_.size());
    instances_.insert(instances_.end(), particles_.begin(), particles_.end());
    // Add a few leaves from each nearby crown, independently of the wrapping
    // wind patch. Their phase must survive changes in the set of nearby trees.
    for (const auto& tree : trees_) {
        if (tree.crownHeight <= 0 || glm::distance(xz(tree.root), center) > 37) continue;
        high = std::max(high, tree.root.y + tree.crownHeight);
        const float phase = glm::fract(glm::dot(xz(tree.root), vec2(0.317f, 0.769f)));
        int leaves = 0;
        for (auto leaf : particles_) {
            if (leaf.normal.y > 1.5f) continue; // location 8.x, leaf sprites only
            leaf.normal.x = glm::fract(leaf.normal.x + phase);
            leaf.texCoord.x = tree.crownHeight;
            leaf.color = vec4(tree.root, tree.radius);
            leaf.boneWeights = vec4(tree.leafTint, 0);
            instances_.push_back(leaf);
            if (++leaves >= 10) break;
        }
    }
    const vec3 extent(52, 0, 52);
    ranges_.push_back({drift_, {vec3(center.x, low - 1, center.y) - extent,
        vec3(center.x, high + 8, center.y) + extent}, mat4(1),
        {start, static_cast<std::uint32_t>(instances_.size() - start)}});

    // Fixed orbits, never camera-relative. Clear the high ground around the
    // ellipse and fade a flock out before dropping it from the instance stream.
    constexpr float spacing = 240.0f;
    const vec2 origin = origin_ + vec2(-8, -96);
    const auto cell = glm::ivec2(glm::round((center - origin) / spacing));
    for (int z = cell.y - 1; z <= cell.y + 1; ++z) {
        for (int x = cell.x - 1; x <= cell.x + 1; ++x) {
            const vec2 p = origin + vec2(x, z) * spacing;
            if (glm::distance(p, center) > 266) continue;
            auto summit = terrain.renderedHeightAtWorld(p);
            for (int i = 0; i < 16; ++i) {
                const float a = i * 6.2831853f / 16;
                const auto h = terrain.renderedHeightAtWorld(p + vec2(46 * std::cos(a), 27.6f * std::sin(a)));
                if (h && (!summit || *h > *summit)) summit = h;
            }
            if (!summit) continue;
            const vec3 pivot(p.x, *summit + 27, p.y);
            const float phase = x == 0 && z == 0 ? 0.f :
                6.2831853f * randomUnit(seed_ ^ std::uint32_t(x) * 0x9e3779b9u ^ std::uint32_t(z) * 0x85ebca6bu);
            const vec4 orbit(pivot, phase);
            const auto first = static_cast<std::uint32_t>(instances_.size());
            for (auto bird : birds_) {
                bird.color = orbit;
                instances_.push_back(bird);
            }
            const vec3 radius(65, 8, 48);
            ranges_.push_back({flock_, {pivot - radius, pivot + radius}, mat4(1),
                {first, static_cast<std::uint32_t>(birds_.size())}});
        }
    }
}

bool MeadowDetails::update(const TerrainScene& terrain, vec2 eye) {
    if (shrubs_.empty() || !std::isfinite(eye.x) || !std::isfinite(eye.y)) return false;
    const auto cell = glm::ivec2(glm::floor((eye - origin_) / anchorWidth));
    const Key anchor{cell.x, cell.y};
    if (terrain.roadRevision() != roadRevision_) {
        roadRevision_ = terrain.roadRevision();
        tiles_.clear();
        anchor_.reset();
    }
    if (anchor_ == anchor) return false;
    anchor_ = anchor;
    const vec2 center = origin_ + (vec2(cell) + 0.5f) * anchorWidth;
    const auto needed = [&](Key key) {
        const auto p = origin_ + vec2(key.first, key.second) * tileWidth;
        return distanceToBox(center, p - tileWidth / 2, p + tileWidth / 2) <= reach;
    };
    std::erase_if(tiles_, [&](const auto& pair) { return !needed(pair.first); });
    const auto tileAt = glm::ivec2(glm::round((center - origin_) / tileWidth));
    ranges_.clear();
    instances_.clear();
    for (int z = tileAt.y - 2; z <= tileAt.y + 2; ++z) {
        for (int x = tileAt.x - 2; x <= tileAt.x + 2; ++x) {
            Key key{x,z};
            if (!needed(key)) continue;
            auto [tileIt, fresh] = tiles_.try_emplace(key);
            auto& tile = tileIt->second;
            if (fresh) scatter(terrain, key, tile);
            for (const auto& shrub : tile.shrubs)
                if (glm::distance(center, xz(shrub.transform[3])) < 70.0f) ranges_.push_back(shrub);
            for (auto batch : tile.batches) {
                const float d = distanceToBox(center, xz(batch.bounds.minimum), xz(batch.bounds.maximum));
                const bool flowers = batch.part == discs_;
                auto first = tile.instances.begin() + batch.streamed.first;
                const bool insect = batch.part == wings_ || batch.part == glints_;
                const bool scree = !insect && !flowers && first->boneWeights.x < 0.20f;
                if (d > (flowers ? 54.0f : (insect || scree) ? 44.0f : reach)) continue;
                batch.streamed.first = static_cast<std::uint32_t>(instances_.size());
                // Keep the scatter cache intact. Destruction only changes the visible stream.
                if (!cutStones_.empty() && rockParts_.contains(batch.part)) {
                    for (auto it = first; it != first + batch.streamed.count; ++it) {
                        mat4 pose;
                        std::memcpy(&pose, &*it, sizeof(pose));
                        if (!cutStones_.contains({pose[3].x, pose[3].y, pose[3].z})) instances_.push_back(*it);
                    }
                    batch.streamed.count = static_cast<std::uint32_t>(instances_.size()) - batch.streamed.first;
                    if (!batch.streamed.count) continue;
                } else if (insect) {
                    // One draw per tile, but discard distant perches individually.
                    // Leave room for the flight radius and the camera's anchor offset.
                    for (auto it = first; it != first + batch.streamed.count; ++it) {
                        if (glm::distance(center, vec2(it->color)) < 48.f) instances_.push_back(*it);
                    }
                    batch.streamed.count = static_cast<std::uint32_t>(instances_.size()) - batch.streamed.first;
                    if (!batch.streamed.count) continue;
                } else {
                    instances_.insert(instances_.end(), first, first + batch.streamed.count);
                }
                ranges_.push_back(batch);
                if (flowers && d < 23.0f) {
                    batch.part = petals_;
                    ranges_.push_back(batch);
                }
            }
        }
    }
    appendAir(terrain, center);
    return true;
}
} // namespace VulkCore
