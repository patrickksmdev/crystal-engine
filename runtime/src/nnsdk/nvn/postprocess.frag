#version 450

layout(set = 0, binding = 0) uniform sampler2D u_tex;

layout(push_constant) uniform Push {
    vec2 dst_size;
    vec2 inv_dst;
    float intensity;
    int mode;
    float saturation;
    float contrast;
    float gamma;
    float pad;
} pc;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_col;

vec3 apply_color_adjust(vec3 col) {
    if (abs(pc.contrast - 1.0) > 0.001) {
        col = (col - 0.5) * pc.contrast + 0.5;
    }
    if (abs(pc.saturation - 1.0) > 0.001) {
        float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
        col = mix(vec3(luma), col, pc.saturation);
    }
    col = max(col, vec3(0.0));
    if (abs(pc.gamma - 1.0) > 0.001) {
        float inv_g = 1.0 / max(pc.gamma, 0.1);
        col = pow(col, vec3(inv_g));
    }
    return clamp(col, 0.0, 1.0);
}

vec3 sample_sharp_bilinear(vec2 uv, vec2 virtual_res, float sharpness) {
    vec2 texel = uv * virtual_res;
    vec2 texel_center = floor(texel) + 0.5;
    vec2 f = texel - texel_center;
    vec2 s = clamp(f * sharpness, -0.5, 0.5);
    vec2 sharp_uv = (texel_center + s) / virtual_res;
    return texture(u_tex, sharp_uv).rgb;
}

void main() {
    vec3 orig = texture(u_tex, v_uv).rgb;
    float k = clamp(pc.intensity, 0.0, 1.0);
    vec3 col = orig;

    if (pc.mode == 1) {
        // Sharp Bilinear (pixel-art grid ~480x270 scaled cleanly to output)
        float scale = max(1.0, pc.dst_size.y / 270.0);
        vec2 virt = pc.dst_size / max(1.0, floor(scale + 0.25));
        float sharp = mix(1.0, max(2.0, scale * 1.15), k);
        col = mix(orig, sample_sharp_bilinear(v_uv, virt, sharp), k);
    } else if (pc.mode == 2) {
        // CRT Scanlines + subtle aperture grille + mild vignette
        vec2 px = v_uv * pc.dst_size;
        float scan_period = max(2.0, round(pc.dst_size.y / 270.0));
        float phase = fract(px.y / scan_period);
        float scan = 1.0 - (0.30 * k) * pow(sin(phase * 3.14159265), 2.0);

        float sub = mod(floor(px.x), 3.0);
        vec3 mask = vec3(1.0);
        float m_str = 0.08 * k;
        if (sub < 1.0)      mask = vec3(1.0 + m_str, 1.0 - m_str * 0.6, 1.0 - m_str * 0.6);
        else if (sub < 2.0) mask = vec3(1.0 - m_str * 0.6, 1.0 + m_str, 1.0 - m_str * 0.6);
        else                mask = vec3(1.0 - m_str * 0.6, 1.0 - m_str * 0.6, 1.0 + m_str);

        vec2 c = v_uv * 2.0 - 1.0;
        float vig = 1.0 - (0.14 * k) * dot(c * vec2(0.85, 0.95), c * vec2(0.85, 0.95));

        col = clamp(orig * scan * mask * vig * (1.0 + 0.14 * k), 0.0, 1.0);
    } else if (pc.mode == 3) {
        // Warm Handheld LCD grid + slight contrast warmth
        vec2 px = v_uv * pc.dst_size;
        float cell = max(2.0, round(pc.dst_size.y / 270.0));
        float gx = smoothstep(0.0, 0.18, fract(px.x / cell)) * smoothstep(1.0, 0.82, fract(px.x / cell));
        float gy = smoothstep(0.0, 0.18, fract(px.y / cell)) * smoothstep(1.0, 0.82, fract(px.y / cell));
        float grid = mix(1.0, 0.78 + 0.22 * (gx * gy), k);

        vec3 warm = vec3(orig.r * 1.03, orig.g * 1.01, orig.b * 0.96);
        col = clamp(mix(orig, warm, k * 0.6) * grid * (1.0 + 0.05 * k), 0.0, 1.0);
    }

    out_col = vec4(apply_color_adjust(col), 1.0);
}
