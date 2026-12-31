// Instanced Quad point cloud shader supporting variable pixel sizes (1px, 2px, 3px, 5px)
// and dynamic PointCloud2 field offsets, Color Modes, Colormaps, Range, Alpha, and TF.

struct PointUniforms {
    view_proj      : mat4x4<f32>,
    model          : mat4x4<f32>,
    viewport_size  : vec2<f32>,
    point_size_px  : f32,
    point_count    : u32,
    stride_words   : u32,
    x_word         : u32,
    y_word         : u32,
    z_word         : u32,
    color_word     : u32,
    color_mode     : u32,
    colormap       : u32,
    flags          : u32,
    min_val        : f32,
    max_val        : f32,
    min_range_sq   : f32,
    max_range_sq   : f32,
    flat_color     : vec4<f32>,
    color_byte_off : u32,
    _pad0          : u32,
    _pad1          : u32,
    _pad2          : u32,
};

@group(0) @binding(0) var<uniform> u_pc : PointUniforms;
@group(0) @binding(1) var<storage, read> s_points : array<u32>;

struct VertexOut {
    @builtin(position) position : vec4<f32>,
    @location(0)       color    : vec4<f32>,
};

fn is_finite_f32(v : f32) -> bool {
    let bits = bitcast<u32>(v);
    return (bits & 0x7f800000u) != 0x7f800000u;
}

fn cm_turbo(t : f32) -> vec3<f32> {
    let r = clamp(0.1357 + t * (4.6153 + t * (-42.6603 + t * (132.1310 + t * (-152.9423 + t * 59.2863)))), 0.0, 1.0);
    let g = clamp(0.0914 + t * (2.1941 + t * (4.8429 + t * (-14.1850 + t * (4.2772 + t * 2.8295)))), 0.0, 1.0);
    let b = clamp(0.1066 + t * (12.6419 + t * (-60.5820 + t * (110.3627 + t * (-89.9031 + t * 27.3482)))), 0.0, 1.0);
    return vec3<f32>(r, g, b);
}

fn cm_viridis(t : f32) -> vec3<f32> {
    let c0 = vec3<f32>(0.2777, 0.0054, 0.3341);
    let c1 = vec3<f32>(0.1051, 1.4046, 1.3846);
    let c2 = vec3<f32>(-0.3309, 0.2148, 0.0951);
    let c3 = vec3<f32>(-4.6342, -5.7991, -19.3324);
    let c4 = vec3<f32>(6.2283, 14.1799, 56.6906);
    let c5 = vec3<f32>(4.7764, -13.7451, -65.3530);
    let c6 = vec3<f32>(-5.4355, 4.6459, 26.3124);
    return clamp(c0 + t * (c1 + t * (c2 + t * (c3 + t * (c4 + t * (c5 + t * c6))))), vec3<f32>(0.0), vec3<f32>(1.0));
}

fn cm_rainbow(t : f32) -> vec3<f32> {
    let r = clamp(abs(t * 6.0 - 3.0) - 1.0, 0.0, 1.0);
    let g = clamp(2.0 - abs(t * 6.0 - 2.0), 0.0, 1.0);
    let b = clamp(2.0 - abs(t * 6.0 - 4.0), 0.0, 1.0);
    return vec3<f32>(r, g, b);
}

fn apply_colormap(raw_t : f32) -> vec3<f32> {
    var t = clamp(raw_t, 0.0, 1.0);
    if ((u_pc.flags & 1u) != 0u) {
        t = 1.0 - t;
    }
    if (u_pc.colormap == 1u) { return cm_viridis(t); }
    if (u_pc.colormap == 2u) { return vec3<f32>(t, t, t); }
    if (u_pc.colormap == 3u) { return cm_rainbow(t); }
    return cm_turbo(t);
}

fn read_scalar_field(base : u32) -> f32 {
    let w = s_points[base + u_pc.color_word];
    if ((u_pc.flags & 8u) != 0u) {
        let shift = (u_pc.color_byte_off & 3u) * 8u;
        return f32((w >> shift) & 0xffu);
    }
    if ((u_pc.flags & 16u) != 0u) {
        let shift = (u_pc.color_byte_off & 2u) * 8u;
        return f32((w >> shift) & 0xffffu);
    }
    if ((u_pc.flags & 4u) != 0u) {
        return f32(w);
    }
    return bitcast<f32>(w);
}

fn decode_color(base : u32, x : f32, y : f32, z : f32) -> vec3<f32> {
    let mode = u_pc.color_mode;
    if (mode == 0u) {
        return u_pc.flat_color.rgb;
    }
    if (mode == 5u && (u_pc.flags & 2u) != 0u) {
        let rgb = s_points[base + u_pc.color_word];
        return vec3<f32>(
            f32((rgb >> 16u) & 0xffu) / 255.0,
            f32((rgb >> 8u) & 0xffu) / 255.0,
            f32(rgb & 0xffu) / 255.0
        );
    }
    var val = z;
    if (mode == 2u) {
        val = sqrt(x * x + y * y + z * z);
    } else if ((mode == 3u || mode == 4u || mode == 6u) && (u_pc.flags & 2u) != 0u) {
        let s = read_scalar_field(base);
        if (!is_finite_f32(s)) {
            return vec3<f32>(0.5, 0.5, 0.5);
        }
        val = s;
    }
    let denom = max(u_pc.max_val - u_pc.min_val, 0.0001);
    return apply_colormap((val - u_pc.min_val) / denom);
}

const kQuadCorners = array<vec2<f32>, 6>(
    vec2<f32>(-1.0, -1.0),
    vec2<f32>( 1.0, -1.0),
    vec2<f32>( 1.0,  1.0),
    vec2<f32>(-1.0, -1.0),
    vec2<f32>( 1.0,  1.0),
    vec2<f32>(-1.0,  1.0),
);

@vertex
fn vs_main(@builtin(vertex_index) vid : u32,
           @builtin(instance_index) iid : u32) -> VertexOut {
    var out : VertexOut;
    let base = iid * u_pc.stride_words;
    let x = bitcast<f32>(s_points[base + u_pc.x_word]);
    let y = bitcast<f32>(s_points[base + u_pc.y_word]);
    let z = bitcast<f32>(s_points[base + u_pc.z_word]);

    if (!is_finite_f32(x) || !is_finite_f32(y) || !is_finite_f32(z)) {
        out.position = vec4<f32>(2.0, 2.0, 2.0, 1.0);
        out.color = vec4<f32>(0.0);
        return out;
    }

    let r2 = x * x + y * y + z * z;
    if (r2 < u_pc.min_range_sq || r2 > u_pc.max_range_sq) {
        out.position = vec4<f32>(2.0, 2.0, 2.0, 1.0);
        out.color = vec4<f32>(0.0);
        return out;
    }

    let world_pos = u_pc.model * vec4<f32>(x, y, z, 1.0);
    var clip = u_pc.view_proj * world_pos;
    if (clip.w <= 0.0001) {
        out.position = vec4<f32>(2.0, 2.0, 2.0, 1.0);
        out.color = vec4<f32>(0.0);
        return out;
    }

    let corner = kQuadCorners[vid];
    let ndc_offset = corner * (u_pc.point_size_px / max(u_pc.viewport_size, vec2<f32>(1.0)));
    clip.x += ndc_offset.x * clip.w;
    clip.y += ndc_offset.y * clip.w;

    out.position = clip;
    out.color = vec4<f32>(decode_color(base, x, y, z), u_pc.flat_color.a);
    return out;
}

@fragment
fn fs_main(in : VertexOut) -> @location(0) vec4<f32> {
    return in.color;
}
