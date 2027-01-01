#include "nodes/core/node_spec_builder.h"
#include "nodes/modules/visual/3d/generative_geometry_nodes.h"

namespace rona::core {

void registerVisual3DNodeSpecs(std::vector<NodeTypeSpec>& out) {
    auto mark3D = [&out](const char* type) {
        for (NodeTypeSpec& spec : out) {
            if (spec.type == type) {
                spec.category = NodeCategory::Visual3D;
                break;
            }
        }
    };

    out.push_back(visualNode(
        "mesh_primitive", "3D Mesh Primitive", {},
        {{"out", NodePortType::Mesh}},
        {choiceParam("shape", "Shape",
                     {"box", "sphere", "torus", "plane", "cylinder", "cone", "capsule",
                      "disc", "grid"},
                     "sphere"),
         floatParam("size", "Size", 0.05f, 8.0f, 1.0f),
         floatParam("segments", "Segments", 3.0f, 96.0f, 24.0f),
         floatParam("rings", "Rings", 2.0f, 48.0f, 12.0f)}));
    mark3D("mesh_primitive");

    out.push_back(visualNode(
        "gltf_mesh", "3D glTF / GLB Mesh", {},
        {{"out", NodePortType::Mesh}, {"material", NodePortType::Material}},
        {textParam("path", "glTF Path", ""),
         floatParam("animation", "Animation Clip (-1 = Rest)", -1.0f, 64.0f, 0.0f),
         floatParam("anim_speed", "Animation Speed", -4.0f, 4.0f, 1.0f),
         colorParam("color", "Base Color Tint", "#FFFFFF"),
         floatParam("metallic", "Metallic", 0.0f, 1.0f, 1.0f),
         floatParam("roughness", "Roughness", 0.04f, 1.0f, 1.0f),
         floatParam("emission", "Emission", 0.0f, 4.0f, 0.0f),
         floatParam("opacity", "Opacity", 0.05f, 1.0f, 1.0f),
         floatParam("normal_scale", "Normal Strength", 0.0f, 4.0f, 1.0f),
         floatParam("occlusion_strength", "Occlusion Strength", 0.0f, 1.0f, 1.0f),
         boolParam("use_texture", "Use Texture", true)}));
    mark3D("gltf_mesh");

    out.push_back(visualNode(
        "material3d", "3D Material",
        {{"base", NodePortType::Material},
         {"texture", NodePortType::Texture},
         {"metallic_roughness", NodePortType::Texture},
         {"normal", NodePortType::Texture},
         {"occlusion", NodePortType::Texture},
         {"emissive", NodePortType::Texture}},
        {{"out", NodePortType::Material}},
        {colorParam("color", "Base Color", "#D8DDE4"),
         floatParam("metallic", "Metallic", 0.0f, 1.0f, 0.1f),
         floatParam("roughness", "Roughness", 0.04f, 1.0f, 0.45f),
         floatParam("emission", "Emission", 0.0f, 4.0f, 0.0f),
         floatParam("opacity", "Opacity", 0.05f, 1.0f, 1.0f),
         floatParam("normal_scale", "Normal Strength", 0.0f, 4.0f, 1.0f),
         floatParam("occlusion_strength", "Occlusion Strength", 0.0f, 1.0f, 1.0f),
         boolParam("unlit", "Unlit", false),
         boolParam("use_texture", "Use Texture", true),
         boolParam("override_color", "Override Color", false),
         boolParam("override_metallic", "Override Metallic", false),
         boolParam("override_roughness", "Override Roughness", false),
         boolParam("override_emission", "Override Emission", false),
         boolParam("override_opacity", "Override Opacity", false),
         boolParam("override_unlit", "Override Unlit", false)}));
    mark3D("material3d");

    out.push_back(visualNode(
        "geo3d", "3D Object",
        {{"mesh", NodePortType::Mesh}, {"material", NodePortType::Material}},
        {{"out", NodePortType::Geometry}},
        {floatParam("pos_x", "Position X", -10.0f, 10.0f, 0.0f),
         floatParam("pos_y", "Position Y", -10.0f, 10.0f, 0.0f),
         floatParam("pos_z", "Position Z", -10.0f, 10.0f, 0.0f),
         floatParam("rot_x", "Rotation X (deg)", -360.0f, 360.0f, 0.0f),
         floatParam("rot_y", "Rotation Y (deg)", -360.0f, 360.0f, 0.0f),
         floatParam("rot_z", "Rotation Z (deg)", -360.0f, 360.0f, 0.0f),
         floatParam("scale", "Scale", 0.05f, 8.0f, 1.0f),
         floatParam("scale_x", "Scale X", 0.05f, 8.0f, 1.0f),
         floatParam("scale_y", "Scale Y", 0.05f, 8.0f, 1.0f),
         floatParam("scale_z", "Scale Z", 0.05f, 8.0f, 1.0f)}));
    mark3D("geo3d");

    out.push_back(visualNode(
        "geo_instancer3d", "3D Instancer",
        {{"geometry", NodePortType::Geometry}},
        {{"out", NodePortType::Geometry}},
        {choiceParam("mode", "Array Mode", {"grid", "linear", "radial"}, "grid"),
         floatParam("count_x", "Count X / Ring", 1.0f, 16.0f, 3.0f),
         floatParam("count_y", "Count Y", 1.0f, 16.0f, 1.0f),
         floatParam("spacing_x", "Spacing X", -10.0f, 10.0f, 1.2f),
         floatParam("spacing_y", "Spacing Y", -10.0f, 10.0f, 1.2f),
         floatParam("spacing_z", "Spacing Z", -10.0f, 10.0f, 1.2f),
         floatParam("radius", "Radial Radius", 0.05f, 20.0f, 2.0f),
         floatParam("start_angle", "Start Angle", 0.0f, 360.0f, 0.0f),
         floatParam("arc_deg", "Arc", 0.0f, 360.0f, 360.0f)}));
    mark3D("geo_instancer3d");

    out.push_back(visualNode(
        "camera3d", "3D Camera", {}, {{"out", NodePortType::Camera}},
        {floatParam("pos_x", "Position X", -20.0f, 20.0f, 0.0f),
         floatParam("pos_y", "Position Y", -20.0f, 20.0f, 0.0f),
         floatParam("pos_z", "Position Z", -20.0f, 20.0f, 4.0f),
         floatParam("target_x", "Target X", -20.0f, 20.0f, 0.0f),
         floatParam("target_y", "Target Y", -20.0f, 20.0f, 0.0f),
         floatParam("target_z", "Target Z", -20.0f, 20.0f, 0.0f),
         floatParam("fov", "Field of View", 10.0f, 120.0f, 45.0f),
         floatParam("near_z", "Near Clip", 0.01f, 5.0f, 0.1f),
         floatParam("far_z", "Far Clip", 1.0f, 300.0f, 100.0f)}));
    mark3D("camera3d");

    out.push_back(visualNode(
        "light3d", "3D Light", {}, {{"out", NodePortType::Light}},
        {choiceParam("type", "Type", {"directional", "point", "spot", "ambient"},
                     "directional"),
         colorParam("color", "Color", "#FFFFFF"),
         floatParam("intensity", "Intensity", 0.0f, 8.0f, 1.6f),
         floatParam("pos_x", "Position X", -20.0f, 20.0f, 3.0f),
         floatParam("pos_y", "Position Y", -20.0f, 20.0f, 4.0f),
         floatParam("pos_z", "Position Z", -20.0f, 20.0f, 4.0f),
         floatParam("dir_x", "Direction X", -1.0f, 1.0f, -0.35f),
         floatParam("dir_y", "Direction Y", -1.0f, 1.0f, -1.0f),
         floatParam("dir_z", "Direction Z", -1.0f, 1.0f, -0.45f),
         floatParam("range", "Range", 0.25f, 40.0f, 12.0f),
         floatParam("cone_inner", "Spot Inner Angle", 1.0f, 85.0f, 24.0f),
         floatParam("cone_outer", "Spot Outer Angle", 2.0f, 89.0f, 40.0f),
         boolParam("cast_shadow", "Cast Shadow", true)}));
    mark3D("light3d");

    out.push_back(visualNode(
        "render3d", "3D Render",
        {{"geo1", NodePortType::Geometry},
         {"geo2", NodePortType::Geometry},
         {"geo3", NodePortType::Geometry},
         {"geo4", NodePortType::Geometry},
         {"geo5", NodePortType::Geometry},
         {"geo6", NodePortType::Geometry},
         {"geo7", NodePortType::Geometry},
         {"geo8", NodePortType::Geometry},
         {"light1", NodePortType::Light},
         {"light2", NodePortType::Light},
         {"light3", NodePortType::Light},
         {"light4", NodePortType::Light},
         {"light5", NodePortType::Light},
         {"light6", NodePortType::Light},
         {"light7", NodePortType::Light},
         {"light8", NodePortType::Light},
         {"camera", NodePortType::Camera},
         {"environment", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {colorParam("clear_color", "Clear Color", "#000000"),
         floatParam("clear_alpha", "Clear Alpha", 0.0f, 1.0f, 0.0f),
         floatParam("ambient", "Ambient", 0.0f, 2.0f, 0.0f),
         floatParam("exposure", "Exposure", 0.05f, 5.0f, 1.0f),
         floatParam("render_scale", "Render Scale", 0.25f, 2.0f, 1.0f),
         choiceParam("render_mode", "Render Pipeline",
                     {"legacy", "fast", "balanced", "cinematic", "custom"}, "legacy"),
         boolParam("shadows", "Shadows", true),
         floatParam("shadow_strength", "Shadow Strength", 0.0f, 1.0f, 0.65f),
         floatParam("shadow_bias", "Shadow Bias", 0.0001f, 0.02f, 0.002f),
         boolParam("environment_background", "Environment Background", false),
         floatParam("environment_intensity", "Environment Intensity", 0.0f, 4.0f, 1.0f),
         floatParam("environment_rotation", "Environment Rotation", 0.0f, 360.0f, 0.0f),
         boolParam("msaa", "MSAA 4x", false),
         choiceParam("tone_map", "Tone Mapping", {"aces", "reinhard", "linear"}, "aces"),
         choiceParam("fog_mode", "Fog", {"off", "linear", "exponential", "exp2"}, "off"),
         colorParam("fog_color", "Fog Color", "#8CA6CC"),
         floatParam("fog_density", "Fog Density", 0.0f, 0.2f, 0.015f),
         floatParam("fog_start", "Fog Start", 0.0f, 100.0f, 2.0f),
         floatParam("fog_end", "Fog End", 1.0f, 300.0f, 40.0f),
         floatParam("fog_height_falloff", "Fog Height Falloff", 0.0f, 1.0f, 0.0f),
         floatParam("fog_height_base", "Fog Height Base", -20.0f, 20.0f, 0.0f),
         boolParam("enable_ssao", "SSAO (Custom)", true),
         floatParam("ssao_strength", "SSAO Strength", 0.0f, 1.0f, 0.75f),
         floatParam("ssao_radius", "SSAO Radius", 0.05f, 3.0f, 0.5f),
         boolParam("enable_bloom", "Bloom (Custom)", true),
         floatParam("bloom_threshold", "Bloom Threshold", 0.0f, 4.0f, 0.8f),
         floatParam("bloom_intensity", "Bloom Intensity", 0.0f, 3.0f, 0.5f),
         floatParam("bloom_radius", "Bloom Radius", 0.25f, 4.0f, 1.0f),
         boolParam("enable_dof", "Depth of Field (Custom)", false),
         floatParam("dof_focus_distance", "DoF Focus Distance", 0.1f, 100.0f, 3.5f),
         floatParam("dof_focus_range", "DoF Focus Range", 0.1f, 100.0f, 3.0f),
         floatParam("dof_strength", "DoF Strength", 0.0f, 1.0f, 0.6f),
         boolParam("enable_fxaa", "FXAA (Custom)", true),
         floatParam("post_vignette", "Vignette", 0.0f, 1.0f, 0.0f),
         floatParam("post_grain", "Film Grain", 0.0f, 0.5f, 0.0f),
         floatParam("post_chromatic", "Chromatic Aberration", 0.0f, 1.0f, 0.0f),
         floatParam("post_saturation", "Saturation", 0.0f, 3.0f, 1.0f),
         floatParam("post_contrast", "Contrast", 0.0f, 3.0f, 1.0f)}));
    mark3D("render3d");

    // Generative geometry family (voxelize -> points -> space colonization -> SDF -> mesh -> AO).
    registerGenerativeGeometryNodeSpecs(out);
    for (NodeTypeSpec& spec : out) {
        if (spec.type == "voxelize" || spec.type == "voxel_points" ||
            spec.type == "space_colonization" || spec.type == "branch_sdf" ||
            spec.type == "sdf_mesh" || spec.type == "mesh_ao")
            spec.category = NodeCategory::Visual3D;
    }
}

} // namespace rona::core
