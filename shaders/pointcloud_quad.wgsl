// Instanced Quad point cloud shader supporting variable pixel sizes (e.g. 1px, 3px, 5px).
// WebGPU PointList is fixed at 1px; this shader expands each point into 2 triangles (6 vertices)
// directly in clip space using viewport dimensions.

struct PointUniforms {
    view_proj     : mat4x4<f32>,
    model         : mat4x4<f32>,
    viewport_size : vec2<f32>,
    point_size_px : f32,
    point_count   : u32,
    stride_words  : u32,
    layout_mode   : u32,
    min_z         : f32,
    max_z         : f32,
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

fn turbo_colormap(t_in : f32) -> vec3<f32> {
    let t = clamp(t_in, 0.0, 1.0);
    let r = clamp(0.1357 + t * (4.6153 + t * (-42.6603 + t * (132.1310 + t * (-152.9423 + t * 59.2863)))), 0.0, 1.0);
    let g = clamp(0.0914 + t * (2.1941 + t * (4.8429 + t * (-14.1850 + t * (4.2772 + t * 2.8295)))), 0.0, 1.0);
    let b = clamp(0.1066 + t * (12.6419 + t * (-60.5820 + t * (110.3627 + t * (-89.9031 + t * 27.3482)))), 0.0, 1.0);
    return vec3<f32>(r, g, b);
}

fn decode_color(base : u32, z : f32) -> vec3<f32> {
    if (u_pc.layout_mode == 1u) {
        let intensity = bitcast<f32>(s_points[base + 3u]);
        return turbo_colormap(clamp(intensity, 0.0, 1.0));
    } else if (u_pc.layout_mode == 2u) {
        let rgb = s_points[base + 3u];
        let r = f32((rgb >> 16u) & 0xffu) / 255.0;
        let g = f32((rgb >> 8u) & 0xffu) / 255.0;
        let b = f32(rgb & 0xffu) / 255.0;
        return vec3<f32>(r, g, b);
    } else if (u_pc.layout_mode == 3u) {
        let intensity = bitcast<f32>(s_points[base + 4u]);
        return turbo_colormap(clamp(intensity, 0.0, 1.0));
    }
    let denom = max(u_pc.max_z - u_pc.min_z, 0.001);
    return turbo_colormap((z - u_pc.min_z) / denom);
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
    let x = bitcast<f32>(s_points[base + 0u]);
    let y = bitcast<f32>(s_points[base + 1u]);
    let z = bitcast<f32>(s_points[base + 2u]);

    if (!is_finite_f32(x) || !is_finite_f32(y) || !is_finite_f32(z)) {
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
    out.color = vec4<f32>(decode_color(base, z), 1.0);
    return out;
}

@fragment
fn fs_main(in : VertexOut) -> @location(0) vec4<f32> {
    return in.color;
}
