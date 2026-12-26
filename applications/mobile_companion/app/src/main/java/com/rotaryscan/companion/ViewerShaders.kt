package com.rotaryscan.companion

import android.opengl.GLES30.*

internal object ViewerShaders {
    const val GEOMETRY_VERTEX = """#version 300 es
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aColor;
layout(location = 2) in vec3 aNormal;

uniform mat4 uMvp;
uniform mat4 uModelView;
uniform float uPointSize;

out vec3 vColor;
out vec3 vViewNormal;
out vec3 vViewPos;
out vec3 vLocalPos;

void main() {
    vec4 viewPos = uModelView * vec4(aPosition, 1.0);
    gl_Position = uMvp * vec4(aPosition, 1.0);
    gl_PointSize = uPointSize;
    vColor = aColor;
    vViewNormal = mat3(uModelView) * aNormal;
    vViewPos = viewPos.xyz;
    vLocalPos = aPosition;
}
"""

    const val GEOMETRY_FRAGMENT = """#version 300 es
precision highp float;

in vec3 vColor;
in vec3 vViewNormal;
in vec3 vViewPos;
in vec3 vLocalPos;

out vec4 fragColor;

uniform int uRenderMode;      // 0=point cloud, 1=solid mesh, 2=wireframe, 3=zebra
uniform int uColorMode;       // 0=ORIGINAL, 1=HEIGHT_Y, 2=HEIGHT_Z, 3=SCIENTIFIC_TURBO, 4=MONOCHROME
uniform float uMinY;
uniform float uMaxY;
uniform float uMinZ;
uniform float uMaxZ;

uniform int uClipEnabled;
uniform int uClipAxis;        // 0=X, 1=Y, 2=Z
uniform float uClipPlane;
uniform int uClipInvert;

uniform int uOverrideTint;
uniform vec3 uTintColor;
uniform float uTintAmount;
uniform float uAlpha;

vec3 safeNormalize(vec3 v) {
    float len2 = dot(v, v);
    if (len2 < 1e-10) return vec3(0.0, 0.0, 1.0);
    return v * inversesqrt(len2);
}

vec3 heightRamp(float t) {
    vec3 c0 = vec3(0.16, 0.40, 0.88); // scientific cobalt blue
    vec3 c1 = vec3(0.14, 0.76, 0.84); // clear cyan
    vec3 c2 = vec3(0.95, 0.76, 0.28); // warm amber
    if (t < 0.5) {
        return mix(c0, c1, t * 2.0);
    }
    return mix(c1, c2, (t - 0.5) * 2.0);
}

// Purple-free perceptual Turbo-inspired scientific ramp
vec3 turboRamp(float t) {
    vec3 c0 = vec3(0.07, 0.16, 0.42); // deep navy
    vec3 c1 = vec3(0.08, 0.62, 0.78); // cyan-blue
    vec3 c2 = vec3(0.18, 0.80, 0.44); // emerald
    vec3 c3 = vec3(0.96, 0.76, 0.15); // warm gold
    vec3 c4 = vec3(0.90, 0.26, 0.16); // vermilion
    if (t < 0.25) return mix(c0, c1, t * 4.0);
    if (t < 0.50) return mix(c1, c2, (t - 0.25) * 4.0);
    if (t < 0.75) return mix(c2, c3, (t - 0.50) * 4.0);
    return mix(c3, c4, (t - 0.75) * 4.0);
}

vec3 resolveBaseColor() {
    float ty = clamp((uMaxY - vLocalPos.y) / max(uMaxY - uMinY, 1e-5), 0.0, 1.0);
    float tz = clamp((vLocalPos.z - uMinZ) / max(uMaxZ - uMinZ, 1e-5), 0.0, 1.0);
    vec3 base = vColor;
    if (uColorMode == 1) {
        base = heightRamp(ty);
    } else if (uColorMode == 2) {
        base = heightRamp(tz);
    } else if (uColorMode == 3) {
        base = turboRamp(ty);
    } else if (uColorMode == 4) {
        base = vec3(0.47, 0.90, 0.77);
    }
    if (uOverrideTint != 0) {
        base = mix(base, uTintColor, clamp(uTintAmount, 0.0, 1.0));
    }
    return base;
}

void main() {
    if (uRenderMode == 0) {
        vec2 pc = gl_PointCoord - vec2(0.5);
        if (dot(pc, pc) > 0.25) discard;
    }

    if (uClipEnabled != 0) {
        float coord = (uClipAxis == 0) ? vLocalPos.x : ((uClipAxis == 1) ? vLocalPos.y : vLocalPos.z);
        float eps = 0.0001;
        if (uClipInvert == 0) {
            if (coord > uClipPlane + eps) discard;
        } else {
            if (coord < uClipPlane - eps) discard;
        }
    }

    vec3 base = resolveBaseColor();
    vec3 outColor = base;

    if (uRenderMode == 0) {
        // Gentle depth cue so point clouds stay dimensional even when EDL is off
        float depthCue = 0.62 + 0.38 * clamp(0.5 + (vViewPos.z + 3.5) * 0.65, 0.0, 1.0);
        outColor = base * depthCue;
    } else if (uRenderMode == 1) {
        // Two-sided studio key + fill + subtle rim lighting
        vec3 N = safeNormalize(vViewNormal);
        vec3 V = safeNormalize(-vViewPos);
        if (dot(N, V) < 0.0) N = -N;
        vec3 L1 = normalize(vec3(-0.4, 0.7, 1.0));
        vec3 L2 = normalize(vec3(0.7, -0.35, 0.45));
        float key = max(dot(N, L1), 0.0);
        float fill = max(dot(N, L2), 0.0);
        float rim = pow(1.0 - max(dot(N, V), 0.0), 3.0);
        vec3 H = safeNormalize(L1 + V);
        float spec = pow(max(dot(N, H), 0.0), 36.0) * 0.16;
        float shade = 0.24 + 0.62 * key + 0.22 * fill + 0.12 * rim;
        outColor = base * shade + vec3(spec);
    } else if (uRenderMode == 2) {
        outColor = base;
    } else {
        // Optical surface continuity Zebra Stripes with fwidth anti-aliasing
        vec3 N = safeNormalize(vViewNormal);
        vec3 V = safeNormalize(-vViewPos);
        if (dot(N, V) < 0.0) N = -N;
        vec3 R = reflect(-V, N);
        float stripeCoord = (R.y * 0.85 + R.x * 0.35 + R.z * 0.25) * 9.0;
        float wave = sin(stripeCoord * 3.14159265);
        float fw = max(fwidth(wave), 0.002);
        float band = smoothstep(-fw, fw, wave);
        vec3 darkStripe = vec3(0.05, 0.10, 0.14);
        vec3 lightStripe = vec3(0.92, 0.96, 0.98);
        float key = 0.82 + 0.18 * max(dot(N, normalize(vec3(-0.35, 0.65, 0.9))), 0.0);
        outColor = mix(darkStripe, lightStripe, band) * key;
        if (uOverrideTint != 0) {
            outColor = mix(outColor, uTintColor, clamp(uTintAmount * 0.45, 0.0, 1.0));
        }
    }

    fragColor = vec4(outColor, uAlpha);
}
"""

    const val EDL_VERTEX = """#version 300 es
out vec2 vUv;
void main() {
    vec2 p;
    if (gl_VertexID == 0) {
        p = vec2(-1.0, -1.0);
    } else if (gl_VertexID == 1) {
        p = vec2(3.0, -1.0);
    } else {
        p = vec2(-1.0, 3.0);
    }
    vUv = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
"""

    const val EDL_FRAGMENT = """#version 300 es
precision highp float;

in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uColorTex;
uniform sampler2D uDepthTex;
uniform vec2 uTexelSize;
uniform float uNear;
uniform float uFar;
uniform float uEdlStrength;
uniform float uEdlRadius;

float linearizeDepth(float d) {
    float zNdc = d * 2.0 - 1.0;
    return (2.0 * uNear * uFar) / max(uFar + uNear - zNdc * (uFar - uNear), 1e-5);
}

float edlContribution(vec2 offsetUv, float logCenter) {
    vec2 sampleUv = clamp(vUv + offsetUv, vec2(0.0), vec2(1.0));
    float dn = texture(uDepthTex, sampleUv).r;
    if (dn >= 0.9999) return 0.0;
    float zN = linearizeDepth(dn);
    float diff = logCenter - log2(max(zN, 1e-5));
    return max(0.0, diff);
}

void main() {
    vec4 base = texture(uColorTex, vUv);
    float d = texture(uDepthTex, vUv).r;
    if (d >= 0.9999) {
        fragColor = base;
        return;
    }

    float zCenter = linearizeDepth(d);
    float logCenter = log2(max(zCenter, 1e-5));
    vec2 stepUv = uTexelSize * uEdlRadius;
    float diag = 0.70710678;

    float response = 0.0;
    response += edlContribution(vec2( 1.0,  0.0) * stepUv, logCenter);
    response += edlContribution(vec2(-1.0,  0.0) * stepUv, logCenter);
    response += edlContribution(vec2( 0.0,  1.0) * stepUv, logCenter);
    response += edlContribution(vec2( 0.0, -1.0) * stepUv, logCenter);
    response += edlContribution(vec2( diag,  diag) * stepUv, logCenter);
    response += edlContribution(vec2(-diag,  diag) * stepUv, logCenter);
    response += edlContribution(vec2( diag, -diag) * stepUv, logCenter);
    response += edlContribution(vec2(-diag, -diag) * stepUv, logCenter);

    float occlusion = response * 0.125;
    float shade = exp(-clamp(uEdlStrength * occlusion * 12.0, 0.0, 1.8));
    fragColor = vec4(base.rgb * shade, base.a);
}
"""

    const val OVERLAY_VERTEX = """#version 300 es
layout(location = 0) in vec3 aPosition;
uniform mat4 uMvp;
uniform float uPointSize;
void main() {
    gl_Position = uMvp * vec4(aPosition, 1.0);
    gl_PointSize = uPointSize;
}
"""

    const val OVERLAY_FRAGMENT = """#version 300 es
precision mediump float;
uniform vec4 uColor;
uniform int uRoundPoint;
out vec4 fragColor;
void main() {
    if (uRoundPoint != 0) {
        vec2 pc = gl_PointCoord - vec2(0.5);
        float r2 = dot(pc, pc);
        if (r2 > 0.25) discard;
        float edge = 1.0 - smoothstep(0.18, 0.25, r2);
        fragColor = vec4(uColor.rgb, uColor.a * edge);
        return;
    }
    fragColor = uColor;
}
"""

    fun compileProgram(vertexSource: String, fragmentSource: String): Int {
        val vs = compileShader(GL_VERTEX_SHADER, vertexSource)
        val fs = compileShader(GL_FRAGMENT_SHADER, fragmentSource)
        val program = glCreateProgram()
        glAttachShader(program, vs)
        glAttachShader(program, fs)
        glLinkProgram(program)
        val linked = IntArray(1)
        glGetProgramiv(program, GL_LINK_STATUS, linked, 0)
        glDeleteShader(vs)
        glDeleteShader(fs)
        check(linked[0] != 0) {
            val log = glGetProgramInfoLog(program)
            glDeleteProgram(program)
            "GL program link failed: $log"
        }
        return program
    }

    private fun compileShader(type: Int, source: String): Int {
        val shader = glCreateShader(type)
        glShaderSource(shader, source)
        glCompileShader(shader)
        val compiled = IntArray(1)
        glGetShaderiv(shader, GL_COMPILE_STATUS, compiled, 0)
        check(compiled[0] != 0) {
            val log = glGetShaderInfoLog(shader)
            glDeleteShader(shader)
            "GL shader compile failed: $log"
        }
        return shader
    }
}
