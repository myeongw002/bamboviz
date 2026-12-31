// Colored 3D line list shader (Ground Grid & XYZ Coordinate Axis).
// Right-handed Z-up coordinate system, WebGPU [0, 1] depth range.

struct CameraUniforms {
    view_proj : mat4x4<f32>,
    model     : mat4x4<f32>,
};

@group(0) @binding(0) var<uniform> u_camera : CameraUniforms;

struct VertexIn {
    @location(0) position : vec3<f32>,
    @location(1) color    : vec4<f32>,
};

struct VertexOut {
    @builtin(position) position : vec4<f32>,
    @location(0)       color    : vec4<f32>,
};

@vertex
fn vs_main(in : VertexIn) -> VertexOut {
    var out : VertexOut;
    let world_pos = u_camera.model * vec4<f32>(in.position, 1.0);
    out.position = u_camera.view_proj * world_pos;
    out.color = in.color;
    return out;
}

@fragment
fn fs_main(in : VertexOut) -> @location(0) vec4<f32> {
    return in.color;
}
