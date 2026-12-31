// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Rounded boxes, their borders and shadows, letters, pictures and cells.

#version 460

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec2 in_across;
layout(location = 2) flat in vec2 in_half;
layout(location = 3) flat in vec4 in_style;  // radius, border, softness, kind
layout(location = 4) in vec4 in_colour;
layout(location = 5) flat in vec4 in_more;

layout(location = 0) out vec4 out_colour;

layout(std140, binding = 0) uniform Screen {
    vec4 scale;  // x: pixels of the screen for each of the 720 lines
} s;

layout(binding = 0) uniform sampler2D picture;

// A cell's radius carries its tone (Canvas::cell).
vec3 tone(float size)
{
    return size < 0.0 ? vec3(1.00, 0.47, 0.36) : size >= 1000.0 ? vec3(0.36, 0.47, 0.54) : vec3(0.70, 0.86, 0.96);
}

float radius(float size)
{
    float r = abs(size);
    return r >= 1000.0 ? r - 1000.0 : r;
}

// How much a cell weighs here, and the way out of it.
vec3 pull(vec2 at, float size, float tight)
{
    float far = max(length(at), 0.001);
    return size == 0.0 ? vec3(0.0) : vec3(at / far, 1.0) * exp(-tight * (far - radius(size)));
}

// Up to four cells that melt into one another. Only what is nearest to the
// first one: each of the others draws its own.
vec4 cell()
{
    float tight = in_more.w;
    vec3 first = in_style.yzx;  // the sizes of two around it, and its own
    vec3 a = pull(in_across, first.z, tight);
    vec3 b = pull(in_across - in_uv, first.x, tight);
    vec3 c = pull(in_across - in_half, first.y, tight);
    vec3 d = pull(in_across - in_more.xy, in_more.z, tight);
    if (max(b.z, max(c.z, d.z)) > a.z) {
        return vec4(0.0);
    }
    vec3 sum = a + b + c + d;
    float away = -log(sum.z) / tight;
    vec3 hue = tone(first.z);
    hue = mix(hue, tone(first.x), smoothstep(0.25, 0.75, b.z / (a.z + b.z)));
    hue = mix(hue, tone(first.y), smoothstep(0.25, 0.75, c.z / (a.z + c.z)));
    hue = mix(hue, tone(in_more.z), smoothstep(0.25, 0.75, d.z / (a.z + d.z)));

    // Lit from above and the left, thin in the middle and thick at its edge.
    float fine = clamp(0.085 / tight, 0.35, 1.0);
    float light = dot(sum.xy / sum.z, vec2(-0.55, -0.835));
    float rim = (away + 3.4 * fine) / (2.3 * fine);
    rim = exp(-rim * rim);
    float depth = exp(min(away, 0.0) / (24.0 * fine));
    // A small one is fuller, or only its edge would be seen.
    vec3 body = hue * (0.075 + 0.42 * (1.0 - fine) + 0.30 * depth * (0.62 + 0.38 * light) + rim * (0.62 + 0.38 * light));
    float inside = clamp(0.5 - away * s.scale.x, 0.0, 1.0);
    float glow = max(away, 0.0);
    glow = (0.15 * exp(-glow / (5.0 * fine)) + 0.06 * exp(-glow / (18.0 * fine))) * max(0.0, 1.0 - glow / (34.0 * fine));
    float cover = inside * 0.95 + (1.0 - inside) * glow;
    vec3 lit = body * inside * 0.95 + hue * (1.0 - inside) * glow;
    return vec4(lit / max(cover, 0.001), cover);
}

void main()
{
    int kind = int(in_style.w + 0.5);
    vec4 colour = in_colour;
    // How the picture moves from pixel to pixel, before any branch.
    vec2 step_x = dFdx(in_uv);

    if (kind == 4) {
        colour *= cell();
    } else if (kind == 1) {
        colour.a *= textureLod(picture, in_uv, 0.0).r;
    } else {
        vec2 corner = abs(in_across) - in_half + in_style.x;
        float away = length(max(corner, vec2(0.0))) + min(max(corner.x, corner.y), 0.0) - in_style.x;
        float cover;
        if (in_style.z > 0.0) {
            cover = 1.0 - smoothstep(-in_style.z, in_style.z, away);
            // A wide one has few steps from dark to light: grain hides them.
            float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;
            colour.rgb += grain * 0.0039 / max(cover * colour.a, 0.02);
        } else {
            cover = clamp(0.5 - away * s.scale.x, 0.0, 1.0);
            if (in_style.y > 0.0 && kind == 0) {
                cover *= clamp(0.5 + (away + in_style.y) * s.scale.x, 0.0, 1.0);
            }
        }
        colour.a *= cover;
        if (kind == 2) {
            // Four samples: a picture shown smaller keeps its thin lines.
            // Pictures keep their shape, so down is as many texels as across.
            // (dFdy is always 0 here: uam multiplies it by a constant deko3d
            // never sets.)
            vec2 texels = vec2(textureSize(picture, 0));
            vec2 step_y = vec2(0.0, step_x.x * texels.x / texels.y);
            vec3 sum = textureLod(picture, in_uv + 0.25 * step_x + 0.25 * step_y, 0.0).rgb;
            sum += textureLod(picture, in_uv - 0.25 * step_x + 0.25 * step_y, 0.0).rgb;
            sum += textureLod(picture, in_uv + 0.25 * step_x - 0.25 * step_y, 0.0).rgb;
            sum += textureLod(picture, in_uv - 0.25 * step_x - 0.25 * step_y, 0.0).rgb;
            colour.rgb *= sum * 0.25;
        } else if (kind == 3) {
            vec2 size = vec2(textureSize(picture, 0));
            colour.rgb *= textureLod(picture, (floor(in_uv * size) + 0.5) / size, 0.0).rgb;
        }
        if (kind >= 2 && in_style.y > 0.0) {
            float shade = smoothstep(-in_style.y, 0.0, away);
            colour.rgb *= 1.0 - 0.85 * shade * shade;
        }
    }
    out_colour = colour;
}
