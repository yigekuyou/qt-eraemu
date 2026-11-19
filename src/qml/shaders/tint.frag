#version 440
// 内置「混色」后处理：把源纹理与一个颜色做两种混合（乘法 / 滤色），
// 再叠饱和度与亮度。用来验证两件事：
//   1. 参数化 shader 的 uniform 槽位（intensity/amount/aux0/aux1/vec0）真的接上了；
//   2. 多层叠加时，后一层吃到的是前一层**处理后**的输出，而不是原图。
//
// 接口契约见 EffectLayer.qml 注释：uniform 块必须在 binding 0，采样器从 binding 1 起。
// 槽位：
//   intensity = 亮度增益（0 = 不变，rgb *= 1 + intensity）
//   amount    = 混色强度 0..1（0 = 完全保留原图）
//   aux0      = 混合模式（0 = 乘法，1 = 滤色）
//   aux1      = 饱和度偏移（0 = 不变，-1 = 灰度）
//   vec0      = 混色颜色（rgb；a 缺省按 1 处理，作为额外权重）
// 全部取默认值（0）时本 shader 是恒等变换 —— 参数没接上时画面不会莫名变黑/变灰。
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float intensity;
    float amount;
    float aux0;
    float aux1;
    vec4 vec0;
};
layout(binding = 1) uniform sampler2D source;

void main() {
    vec4 c = texture(source, qt_TexCoord0);

    vec3 tint = clamp(vec0.rgb, 0.0, 1.0);
    float weight = clamp(amount * max(vec0.a, 0.0), 0.0, 1.0);

    // 两种混合模式：乘法压暗、滤色提亮，aux0 在两者之间插值。
    vec3 mul = c.rgb * tint;
    vec3 scr = 1.0 - (1.0 - c.rgb) * (1.0 - tint);
    vec3 blended = mix(mul, scr, clamp(aux0, 0.0, 1.0));

    vec3 rgb = mix(c.rgb, blended, weight);

    // 饱和度：aux1 = 0 时不动，-1 时完全去色，+1 时约两倍饱和。
    float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    rgb = mix(vec3(luma), rgb, clamp(1.0 + aux1, 0.0, 2.0));

    // 亮度增益。
    rgb *= (1.0 + intensity);

    fragColor = vec4(clamp(rgb, 0.0, 1.0), c.a) * qt_Opacity;
}