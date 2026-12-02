#pragma once
#include "animation/Skeleton.hpp"
struct SpringSettings {
    float stiffness = 1.f;
    float drag = 1.f;
    float gravity = 1.f;
    bool collision = true;
    float bend_limit_degrees = 30.f;
    float bend_speed_degrees_per_second = 180.f;
};

struct SpringSegment {
    // current/previous是尾端的连续两步位置，用差值隐式表示Verlet速度。
    // local_tail是初始目标，length用于约束骨骼长度，不是让头发自由拉伸的弹簧。
    std::uint32_t node;
    DirectX::XMFLOAT3 local_tail, current, previous;
    DirectX::XMFLOAT3 local_direction;
    float length;
    float stiffness;
    float gravity;
    float drag;
    float radius;
    DirectX::XMFLOAT3 gravity_direction;
    // 各接触对的固定距离按原始姿态标定，不按运动中的姿态重新定义。
    std::vector<float> collision_radii;
};

class SpringBoneSystem {
  public:
    // Reset清除运动历史；Step接收固定秒数步长，只修改骨架，不直接修改网格。
    explicit SpringBoneSystem(Skeleton& skeleton);
    void Reset(Skeleton& skeleton);
    void Step(Skeleton& skeleton, float dt, const SpringSettings& settings);
    const std::vector<SpringSegment>& Segments() const {
        return segments_;
    }

    float MaximumLengthError(const Skeleton& skeleton) const;

  private:
    std::vector<SpringSegment> segments_;
};
