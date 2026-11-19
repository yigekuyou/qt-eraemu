#version 440
// 内置 CRT 后处理：扫描线 + 暗角。
// 接口契约见 EffectLayer.qml 注释：uniform 块必须在 binding 0，采样器从 binding 1 起。
// 槽位：intensity=扫描线深度，amount=暗角强度。
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float intensity;
    float amount;
};
layout(binding = 1) uniform sampler2D source;

void main() {
    vec4 c = texture(source, qt_TexCoord0);

    // 扫描线：按设备像素行，奇数行压暗
    float scan = (mod(floor(gl_FragCoord.y), 2.0) < 0.5) ? 1.0 : (1.0 - intensity);

    // 暗角：中心 1.0，四角 (1-amount)
    vec2 p = qt_TexCoord0 - vec2(0.5);
    float vig = clamp(1.0 - amount * dot(p, p) * 2.0, 0.0, 1.0);

    fragColor = vec4(c.rgb * scan * vig, c.a) * qt_Opacity;
}
