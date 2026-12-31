// Compute shader validating WebGPU Compute Pipeline & Dispatch on the shared Dawn device.
// Counts valid finite points within bounds and outputs normalized xyz + packed validity flag.

struct FilterParams {
    point_count  : u32,
    stride_words : u32,
    max_radius_sq : f32,
    _pad         : u32,
};

struct FilteredPoint {
    pos_and_flag : vec4<f32>, // xyz, w=1.0 if valid else 0.0
};

@group(0) @binding(0) var<uniform> u_params : FilterParams;
@group(0) @binding(1) var<storage, read> s_input : array<u32>;
@group(0) @binding(2) var<storage, read_write> s_output : array<FilteredPoint>;
@group(0) @binding(3) var<storage, read_write> s_valid_count : atomic<u32>;

fn is_finite_f32(v : f32) -> bool {
    let bits = bitcast<u32>(v);
    return (bits & 0x7f800000u) != 0x7f800000u;
}

@compute @workgroup_size(256)
fn cs_main(@builtin(global_invocation_id) gid : vec3<u32>) {
    let idx = gid.x;
    if (idx >= u_params.point_count) {
        return;
    }
    let base = idx * u_params.stride_words;
    let x = bitcast<f32>(s_input[base + 0u]);
    let y = bitcast<f32>(s_input[base + 1u]);
    let z = bitcast<f32>(s_input[base + 2u]);

    var valid = is_finite_f32(x) && is_finite_f32(y) && is_finite_f32(z);
    if (valid) {
        let r2 = x * x + y * y + z * z;
        valid = r2 <= u_params.max_radius_sq;
    }

    if (valid) {
        s_output[idx].pos_and_flag = vec4<f32>(x, y, z, 1.0);
        atomicAdd(&s_valid_count, 1u);
    } else {
        s_output[idx].pos_and_flag = vec4<f32>(0.0, 0.0, 0.0, 0.0);
    }
}
