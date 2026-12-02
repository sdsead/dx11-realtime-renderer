// C++ UploadPose上传b3；joints是矩阵调色板索引，weights由导入阶段保证总和约为1。
cbuffer SkinningConstants : register(b3) {
    float4x4 skin_matrices[256];
};

float4x4 SkinMatrix(uint4 joints, float4 weights) {
    // 线性混合蒙皮：加权组合最多4个骨骼矩阵，再变换该顶点。
    return skin_matrices[joints.x] * weights.x + skin_matrices[joints.y] * weights.y +
           skin_matrices[joints.z] * weights.z + skin_matrices[joints.w] * weights.w;
}

void SkinVertex(float3 p, float3 n, uint4 joints, float4 weights, out float3 position, out float3 normal) {
    // 先得到姿态后的资源空间几何，之后各入口再做场景/相机或光源变换。
    float4x4 skin = SkinMatrix(joints, weights);
    position = mul(float4(p, 1), skin).xyz;
    float3 a = skin[0].xyz;
    float3 b = skin[1].xyz;
    float3 c = skin[2].xyz;
    float3x3 cofactors = float3x3(cross(b, c), cross(c, a), cross(a, b));
    float determinant = dot(a, cross(b, c));
    normal = normalize(mul(n, cofactors) / determinant); // 使用混合蒙皮矩阵的逆转置变换法线。
}
