#include "animation/SpringBoneSystem.hpp"
#include <algorithm>
#include <cmath>
using namespace DirectX;
namespace {
XMVECTOR Perpendicular(FXMVECTOR direction, FXMVECTOR axis) {
    auto p = direction - axis * XMVectorGetX(XMVector3Dot(direction, axis));
    if (XMVectorGetX(XMVector3LengthSq(p)) < 1e-10f) {
        p = XMVector3Cross(axis, std::abs(XMVectorGetY(axis)) < .9f ? XMVectorSet(0, 1, 0, 0)
                                                                    : XMVectorSet(1, 0, 0, 0));
    }

    return XMVector3Normalize(p);
}
}

SpringBoneSystem::SpringBoneSystem(Skeleton& skeleton) {
    Reset(skeleton);
}

void SpringBoneSystem::Reset(Skeleton& skeleton) {
    // 从当前姿态建立尾端与长度，将previous=current作为零初速度。
    // 碰撞容差另用作者原始姿态标定，避免转头后把穿透重新定义为合法发型。
    segments_.clear();
    const auto& asset = skeleton.Asset();
    Skeleton authored(asset);

    for (const auto& chain : asset.chains) {
        for (std::size_t i = 0; i < chain.nodes.size(); ++i) {
            auto node = chain.nodes[i];
            auto anchor_position = skeleton.Position(node);
            auto anchor = XMLoadFloat3(&anchor_position);
            XMVECTOR tail;

            if (i + 1 < chain.nodes.size()) {
                auto p = skeleton.Position(chain.nodes[i + 1]);
                tail = XMLoadFloat3(&p);
            } else {
                auto p = skeleton.Position(chain.nodes[i - 1]);
                tail = anchor + (anchor - XMLoadFloat3(&p)) * .7f;
            }

            SpringSegment segment{};
            segment.node = node;
            segment.length = XMVectorGetX(XMVector3Length(tail - anchor));
            XMStoreFloat3(&segment.local_tail,
                          XMVector3TransformCoord(tail, XMMatrixInverse(nullptr, skeleton.World(node))));
            XMStoreFloat3(&segment.local_direction, XMVector3Normalize(XMLoadFloat3(&segment.local_tail)));
            XMStoreFloat3(&segment.current, tail);
            segment.previous = segment.current;
            segment.stiffness = chain.stiffness;
            segment.gravity = chain.gravity;
            segment.drag = chain.drag;
            segment.radius = chain.hit_radius;
            segment.gravity_direction = chain.gravity_direction;
            segments_.push_back(segment);
            auto& saved = segments_.back();
            auto authored_anchor = authored.Position(node);
            XMVECTOR authored_tail;

            if (i + 1 < chain.nodes.size()) {
                auto p = authored.Position(chain.nodes[i + 1]);
                authored_tail = XMLoadFloat3(&p);
            } else {
                auto p = authored.Position(chain.nodes[i - 1]);
                authored_tail = XMLoadFloat3(&authored_anchor) +
                                (XMLoadFloat3(&authored_anchor) - XMLoadFloat3(&p)) * .7f;
            }

            for (const auto& collider : asset.colliders) {
                auto center =
                    XMVector3TransformCoord(XMLoadFloat3(&collider.offset), authored.World(collider.node));
                const float rest_distance = XMVectorGetX(XMVector3Length(authored_tail - center));
                // 骨架中的近似碰撞球已与刘海和下垂发尾存在重叠。
                // 保留原发型的接触容差，避免在第一帧把头发弹开。
                saved.collision_radii.push_back(
                    (std::min)(collider.radius + saved.radius, (std::max)(0.f, rest_distance - 1e-5f)));
            }
        }
    }
}

void SpringBoneSystem::Step(Skeleton& skeleton, float dt, const SpringSettings& settings) {
    // 按发链顺序处理：预测尾端 -> 长度/弯曲/碰撞约束 -> 回写速度历史与骨骼旋转。
    // 前段旋转更新子树，因此后段的锚点能随新的父骨骼运动。
    for (auto& segment : segments_) {
        if (segment.length < 1e-6f) {
            continue;
        }

        auto anchor_position = skeleton.Position(segment.node);
        auto anchor = XMLoadFloat3(&anchor_position);
        auto target =
            XMVector3TransformCoord(XMLoadFloat3(&segment.local_tail), skeleton.World(segment.node));
        auto current = XMLoadFloat3(&segment.current), previous = XMLoadFloat3(&segment.previous);
        // Verlet：位置差延续惯性，阻尼削减惯性；恢复力和重力按dt²改变位置。
        auto next =
            current + (current - previous) * (1 - std::clamp(segment.drag * settings.drag, 0.f, .98f));
        next += (target - current) * (segment.stiffness * settings.stiffness * 180.f * dt * dt);
        next +=
            XMLoadFloat3(&segment.gravity_direction) * (segment.gravity * settings.gravity * 9.81f * dt * dt);
        auto direction = next - anchor;

        if (XMVectorGetX(XMVector3LengthSq(direction)) < 1e-12f) {
            direction = target - anchor;
        }
        // 将预测尾端拉回固定长度球面，防止运动时发链被越拉越长。
        next = anchor + XMVector3Normalize(direction) * segment.length;
        // 不把求解器的穿透纠正计入Verlet速度；接触不产生恢复反弹。
        auto velocity = next - current;
        bool touched = false;
        std::vector<std::size_t> contacts;
        auto rest_axis = XMVector3Normalize(target - anchor);
        const float bend_cosine =
            std::cos(XMConvertToRadians(std::clamp(settings.bend_limit_degrees, 0.f, 180.f)));
        auto unit = XMVector3Normalize(next - anchor);

        if (XMVectorGetX(XMVector3Dot(unit, rest_axis)) < bend_cosine) {
            unit = rest_axis * bend_cosine +
                   Perpendicular(unit, rest_axis) * std::sqrt((std::max)(0.f, 1 - bend_cosine * bend_cosine));
            next = anchor + unit * segment.length;
            touched = true;
        }
        // 在父骨骼的初始姿态空间中，从碰撞迫使的弯折逐步回落。
        auto local_direction = XMVector3Normalize(
            XMVector3TransformNormal(next - anchor, XMMatrixInverse(nullptr, skeleton.World(segment.node))));
        auto last_direction = XMLoadFloat3(&segment.local_direction);
        const float step_cosine =
            std::cos(XMConvertToRadians(std::clamp(settings.bend_speed_degrees_per_second * dt, 0.f, 180.f)));
        if (XMVectorGetX(XMVector3Dot(local_direction, last_direction)) < step_cosine) {
            local_direction = last_direction * step_cosine + Perpendicular(local_direction, last_direction) *
                                                                 std::sqrt(1 - step_cosine * step_cosine);
            next = anchor + XMVector3Normalize(
                                XMVector3TransformNormal(local_direction, skeleton.World(segment.node))) *
                                segment.length;
            touched = true;
        }
        // 求“固定骨长球面”和“碰撞球面”的交圆，在不拉长骨骼的前提下推出穿透。
        // 多轮处理多个碰撞球；这些球是近似约束，不是逐三角形头皮碰撞。
        if (settings.collision) {
            for (int iteration = 0; iteration < 3; ++iteration) {
                for (std::size_t c = 0; c < skeleton.Asset().colliders.size(); ++c) {
                    const auto& collider = skeleton.Asset().colliders[c];
                    auto center = XMVector3TransformCoord(XMLoadFloat3(&collider.offset),
                                                          skeleton.World(collider.node));
                    const float radius = segment.collision_radii[c];

                    if (XMVectorGetX(XMVector3LengthSq(next - center)) >= radius * radius) {
                        continue;
                    }

                    auto toward = center - anchor;
                    float distance = XMVectorGetX(XMVector3Length(toward));

                    if (distance < 1e-6f) {
                        continue;
                    }

                    auto axis = toward / distance;
                    float cosine = (segment.length * segment.length + distance * distance - radius * radius) /
                                   (2 * segment.length * distance);
                    if (cosine <= -1 || cosine >= 1) {
                        continue; // 不存在可行的交圆，或两个球面没有相交。
                    }

                    auto unit = XMVector3Normalize(next - anchor);
                    auto perpendicular = Perpendicular(unit, axis);
                    auto corrected = axis * cosine + perpendicular * std::sqrt(1 - cosine * cosine);
                    next = anchor + corrected * segment.length;
                    touched = true;
                    contacts.push_back(c);
                }
            }
        }
        // 球体接触约束优先于可选的形状和回落速率控制。
        local_direction = XMVector3Normalize(
            XMVector3TransformNormal(next - anchor, XMMatrixInverse(nullptr, skeleton.World(segment.node))));
        XMStoreFloat3(&segment.local_direction, local_direction);

        if (touched) {
            auto bone_axis = XMVector3Normalize(next - anchor);
            velocity -= bone_axis * XMVectorGetX(XMVector3Dot(velocity, bone_axis));
            auto remove_inward = [&](FXMVECTOR normal) {
                auto tangent = normal - bone_axis * XMVectorGetX(XMVector3Dot(normal, bone_axis));
                if (XMVectorGetX(XMVector3LengthSq(tangent)) < 1e-10f) {
                    return;
                }

                tangent = XMVector3Normalize(tangent);
                const float inward = XMVectorGetX(XMVector3Dot(velocity, tangent));

                if (inward < 0) {
                    velocity -= tangent * inward;
                }
            };

            for (int pass = 0; pass < 3; ++pass) {
                for (auto c : contacts) {
                    const auto& collider = skeleton.Asset().colliders[c];
                    auto center = XMVector3TransformCoord(XMLoadFloat3(&collider.offset),
                                                          skeleton.World(collider.node));
                    remove_inward(XMVector3Normalize(next - center));
                }

                if (contacts.empty() &&
                    XMVectorGetX(XMVector3Dot(bone_axis, rest_axis)) <= bend_cosine + 1e-5f) {
                    remove_inward(rest_axis - bone_axis * bend_cosine);
                }
            }
            // 由修正后的合法速度重建previous，避免把推离碰撞球的位移当成新动能。
            XMStoreFloat3(&segment.previous, next - velocity);
        } else {
            segment.previous = segment.current;
        }

        XMStoreFloat3(&segment.current, next);
        skeleton.SetWorldRotation(segment.node, target - anchor, next - anchor);
    }
}

float SpringBoneSystem::MaximumLengthError(const Skeleton& skeleton) const {
    float maximum = 0;
    for (const auto& segment : segments_) {
        auto p = skeleton.Position(segment.node);
        float length = XMVectorGetX(XMVector3Length(XMLoadFloat3(&segment.current) - XMLoadFloat3(&p)));
        maximum = (std::max)(maximum, std::abs(length - segment.length));
    }

    return maximum;
}
