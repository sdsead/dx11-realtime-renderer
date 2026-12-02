#include "renderer/D3D11Renderer.hpp"
#include <algorithm>
#include <cmath>
using namespace DirectX;

void D3D11Renderer::ResetTemporalHistory(const char* reason) {
    taa_.Reset();
    temporal_jitter_ = 0;
    temporal_previous_valid_ = false;
    temporal_reset_reason_ = reason;
    ++temporal_resets_;
}

bool D3D11Renderer::SetAAMode(AAMode mode) {
    const bool ssaa = mode == AAMode::SSAA;
    const bool taa = mode == AAMode::TAA;

    if (ssaa == ssaa_enabled_ && taa == taa_enabled_) {
        return true;
    }

    const UINT width = static_cast<UINT>(viewport_.Width);
    const UINT height = static_cast<UINT>(viewport_.Height);
    auto next_ssaa = ssaa_;
    auto next_ssao = ssao_;
    auto next_taa = taa_;
    auto next_geometry = temporal_geometry_;
    // 原资源一直保留，准备失败直接丢弃局部资源，无需再次分配来恢复。
    if (taa && (!next_taa.Resize(context_.Get(), width, height) ||
                !next_geometry.Resize(context_.Get(), width, height))) {
        return false;
    }

    if (!next_ssaa.Resize(context_.Get(), width, height, ssaa, NeedsHdr(), taa) ||
        !next_ssao.Resize(context_.Get(), next_ssaa.Width(), next_ssaa.Height())) {
        return false;
    }

    if (taa && IsHairActive()) {
        auto requested = CurrentContent();
        requested.animated = false;

        if (!SelectContent(requested)) {
            return false;
        }
        // TAA目标始终为线性浮点；静态材质重载只需更新是否执行色调映射。
        next_ssaa.SetHdrOutput(NeedsHdr());
    }

    ssaa_ = std::move(next_ssaa);
    ssao_ = std::move(next_ssao);
    taa_ = std::move(next_taa);
    temporal_geometry_ = std::move(next_geometry);
    ssaa_enabled_ = ssaa;
    taa_enabled_ = taa;
    temporal_debug_ = TaaDebugView::Resolved;
    ResetTemporalHistory("AA mode changed");
    return true;
}

bool D3D11Renderer::AddTemporalOccluder() {
    MeshData data;
    // 用于观察遮挡物移开后的历史恢复。
    const XMFLOAT3 points[] = {{-.22f, -.7f, -.12f}, {.22f, -.7f, -.12f}, {.22f, .7f, -.12f},
                               {-.22f, .7f, -.12f},  {-.22f, -.7f, .12f}, {.22f, -.7f, .12f},
                               {.22f, .7f, .12f},    {-.22f, .7f, .12f}};
    const unsigned faces[][4] = {{0, 3, 2, 1}, {5, 6, 7, 4}, {4, 7, 3, 0},
                                 {1, 2, 6, 5}, {3, 7, 6, 2}, {4, 0, 1, 5}};
    for (const auto& face : faces) {
        auto a = XMLoadFloat3(&points[face[0]]), b = XMLoadFloat3(&points[face[1]]),
             c = XMLoadFloat3(&points[face[2]]);
        XMFLOAT3 normal;
        XMStoreFloat3(&normal, XMVector3Normalize(XMVector3Cross(b - a, c - a)));
        const unsigned base = static_cast<unsigned>(data.vertices.size());
        const XMFLOAT2 uv[] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}};

        for (unsigned i = 0; i < 4; ++i) {
            const auto& p = points[face[i]];
            data.vertices.push_back(
                {{p.x, p.y, p.z}, {1, 1, 1}, {normal.x, normal.y, normal.z}, {uv[i].x, uv[i].y}});
        }

        data.indices.insert(data.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    Mesh mesh;
    if (!mesh.Initialize(*device_.Get(), data)) {
        return false;
    }

    const auto index = meshes_.size();
    meshes_.push_back(std::move(mesh));
    model_materials_.push_back(GpuAsset{});
    RenderObject object;
    object.mesh_index = index;
    object.transform.position = {.9f, 2.25f, -.65f};
    object.color = {.06f, .3f, .65f, 1};
    object.draw_outline = false;
    render_objects_.push_back(object);
    scene_triangles_ += 12;
    return true;
}

void D3D11Renderer::UpdateTemporalDemo(double dt) {
    if (!temporal_demo_) {
        return;
    }

    temporal_time_ += dt;
    const float t = static_cast<float>(temporal_time_);

    for (size_t i = 0; i < render_objects_.size(); ++i) {
        render_objects_[i].transform = temporal_base_transforms_[i];
    }

    if (temporal_motion_ == TemporalMotion::CameraOrbit) {
        camera_yaw_ = temporal_camera_yaw_ + .16f * std::sin(t * .8f);
    }

    if (temporal_motion_ == TemporalMotion::RigidCharacter) {
        render_objects_[0].transform.rotation.y += .24f * std::sin(t * 1.1f);
        render_objects_[0].transform.position.x += .16f * std::sin(t * .7f);
    }

    if (temporal_motion_ == TemporalMotion::MovingOccluder) {
        render_objects_.back().transform.position.x = .9f * std::cos(t * 1.4f);
    }
}

float D3D11Renderer::ObjectOutlineWidth(const RenderObject& object) const {
    float width = outline_width_;
    if (scene_selection_ == 0) {
        width /= (std::max)({object.transform.scale.x, object.transform.scale.y, object.transform.scale.z});
    }

    return width;
}

void D3D11Renderer::DrawTemporalGeometry(const XMMATRIX& view, const XMMATRIX& projection,
                                         const XMMATRIX& jittered_projection) {
    temporal_geometry_.Begin(context_.Get());
    const bool has_previous_frame =
        temporal_previous_valid_ && temporal_previous_worlds_.size() == render_objects_.size();
    const auto previous_view = has_previous_frame ? XMLoadFloat4x4(&temporal_previous_view_) : view;
    const auto previous_projection =
        has_previous_frame ? XMLoadFloat4x4(&temporal_previous_projection_) : projection;
    const TemporalCameraMatrices camera{view, projection, jittered_projection, previous_view,
                                        previous_projection};
    for (size_t i = 0; i < render_objects_.size(); ++i) {
        const auto& object = render_objects_[i];
        if (IsPortrait() && studio_enabled_ && object.mesh_index == 1) {
            continue;
        }

        const auto world = ObjectWorld(object);
        const auto previous_world =
            has_previous_frame ? XMLoadFloat4x4(&temporal_previous_worlds_[i]) : world;
        const auto& asset = model_materials_[object.mesh_index];
        auto draw = [&](float outline) {
            if (asset.ranges.empty()) {
                temporal_geometry_.Draw(context_.Get(), meshes_[object.mesh_index], world, previous_world,
                                        camera, float(i + 1), 0, 0, nullptr, nullptr, -1, outline);
            } else {
                for (const auto& range : asset.ranges) {
                    const auto& material = asset.materials[range.material_index];
                    temporal_geometry_.Draw(context_.Get(), meshes_[object.mesh_index], world, previous_world,
                                            camera, float(i + 1), range.first_index, range.index_count,
                                            material.texture.Get(), sampler_.Get(), material.alpha_cutoff,
                                            outline);
                }
            }
        };

        draw(0);

        if (outlines_ && object.draw_outline) {
            draw(ObjectOutlineWidth(object));
        }
    }
}

std::uint64_t D3D11Renderer::TemporalSignature() const {
    // 按字段散列，不读取有填充字节的业务对象；普通相机和刚体运动不触发清历史。
    std::uint64_t hash = 1469598103934665603ull;
    auto mix = [&](const auto& value) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
        for (size_t i = 0; i < sizeof(value); ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };

    mix(fov_degrees_);
    mix(shading_override_);
    mix(toon_);
    mix(studio_enabled_);
    mix(material_textures_enabled_);
    mix(base_color_);
    mix(outlines_);
    mix(outline_width_);
    mix(shadows_);
    mix(show_uv_debug_texture_);
    mix(debug_view_);
    mix(wireframe_);
    mix(light_direction_);
    mix(light_strength_);
    mix(exposure_);
    mix(highlight_strength_);
    mix(ssao_enabled_);
    mix(ssao_settings_.radius);
    mix(ssao_settings_.bias);
    mix(ssao_settings_.strength);
    mix(environment_enabled_);
    mix(environment_strength_);
    mix(reflection_strength_);
    mix(pbr_style_);
    mix(taa_settings_.history_weight);
    mix(taa_settings_.depth_tolerance);
    mix(taa_settings_.neighborhood_clip);
    mix(fallback_material_.color);
    mix(fallback_material_.specular);
    mix(fallback_material_.studio.shade);
    mix(fallback_material_.studio.light);
    mix(fallback_material_.studio.params);
    mix(fallback_material_.metallic);
    mix(fallback_material_.roughness);
    mix(fallback_material_.alpha_cutoff);
    mix(fallback_material_.shading);
    mix(fallback_material_.follow_scene);

    for (const auto& object : render_objects_) {
        mix(object.color);
    }

    for (const auto& asset : model_materials_) {
        for (const auto& material : asset.materials) {
            mix(material.color);
            mix(material.alpha_cutoff);
            mix(material.specular);
            mix(material.studio.shade);
            mix(material.studio.light);
            mix(material.studio.params);
            mix(material.shading);
            mix(material.follow_scene);
            mix(material.metallic);
            mix(material.roughness);
        }
    }

    return hash;
}
