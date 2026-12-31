//! Compiler target is the common subset enabled by TVKMetal on the local 320M ICD.
//! See vulkan/driver/tvk_physical_device.c. Leave unimplemented capabilities at zero.
use metal2vulkan::{device::*, vk};

/// The formats vulkan/driver/tvk_format.c marks VX that Metal has too, plus the
/// scaled forms the translator fetches when a shader reads an 8- or 16-bit
/// integer as float. Widths the driver has no scaled entry for stay out, so
/// the translator decides for itself how to answer those.
pub fn vertex_formats() -> Vec<vk::Format> {
    use vk::Format as F;
    vec![
        F::R8_UINT, F::R8_SINT, F::R8_UNORM, F::R8_SNORM, F::R8_USCALED, F::R8_SSCALED,
        F::R8G8_UINT, F::R8G8_SINT, F::R8G8_UNORM, F::R8G8_SNORM, F::R8G8_USCALED, F::R8G8_SSCALED,
        F::R8G8B8_UINT, F::R8G8B8_SINT, F::R8G8B8_UNORM, F::R8G8B8_SNORM,
        F::R8G8B8A8_UINT, F::R8G8B8A8_SINT, F::R8G8B8A8_UNORM, F::R8G8B8A8_SNORM,
        F::R8G8B8A8_USCALED, F::R8G8B8A8_SSCALED, F::B8G8R8A8_UNORM,
        F::R16_UINT, F::R16_SINT, F::R16_UNORM, F::R16_SNORM, F::R16_SFLOAT,
        F::R16_USCALED, F::R16_SSCALED,
        F::R16G16_UINT, F::R16G16_SINT, F::R16G16_UNORM, F::R16G16_SNORM, F::R16G16_SFLOAT,
        F::R16G16_USCALED, F::R16G16_SSCALED,
        F::R16G16B16_UINT, F::R16G16B16_SINT, F::R16G16B16_UNORM, F::R16G16B16_SNORM,
        F::R16G16B16_SFLOAT,
        F::R16G16B16A16_UINT, F::R16G16B16A16_SINT, F::R16G16B16A16_UNORM,
        F::R16G16B16A16_SNORM, F::R16G16B16A16_SFLOAT, F::R16G16B16A16_USCALED,
        F::R16G16B16A16_SSCALED,
        F::R32_UINT, F::R32_SINT, F::R32_SFLOAT,
        F::R32G32_UINT, F::R32G32_SINT, F::R32G32_SFLOAT,
        F::R32G32B32_UINT, F::R32G32B32_SINT, F::R32G32B32_SFLOAT,
        F::R32G32B32A32_UINT, F::R32G32B32A32_SINT, F::R32G32B32A32_SFLOAT,
        F::A2B10G10R10_UNORM_PACK32, F::A2B10G10R10_SNORM_PACK32,
    ]
}

pub fn device() -> Result<Device, metal2vulkan::error::Error> {
    let mut d = DeviceDescription::new(ApiVersion::V1_2);
    d.features.extend([
        VkFeature::ShaderInt64,
        VkFeature::ShaderStorageImageWriteWithoutFormat,
        VkFeature::ShaderStorageImageArrayDynamicIndexing,
        VkFeature::BufferDeviceAddress,
        VkFeature::ShaderSampledImageArrayDynamicIndexing,
    ]);
    let l = &mut d.limits;
    l.max_compute_work_group_size = [512, 512, 64];
    l.max_compute_work_group_invocations = 512;
    l.max_compute_shared_memory_size = 16384 - 32;
    l.max_push_constants_size = 128;
    l.max_bound_descriptor_sets = 4;
    l.max_per_stage_descriptor_samplers = 16;
    l.max_per_stage_descriptor_uniform_buffers = 12;
    l.max_per_stage_descriptor_storage_buffers = 4;
    l.max_per_stage_descriptor_sampled_images = 16;
    l.max_per_stage_descriptor_storage_images = 4;
    l.max_per_stage_resources = 128;
    l.max_descriptor_set_uniform_buffers = 72;
    l.max_descriptor_set_storage_buffers = 24;
    l.max_storage_buffer_range = 128 * 1024 * 1024;
    l.max_uniform_buffer_range = 65536;
    l.min_storage_buffer_offset_alignment = 256;
    l.min_uniform_buffer_offset_alignment = 256;
    l.max_image_dimension_2d = 8192;
    l.max_vertex_input_attributes = 16;
    l.max_vertex_input_bindings = 16;
    l.max_vertex_input_attribute_offset = 2047;
    l.max_vertex_input_binding_stride = 2048;
    l.max_vertex_output_components = 64;
    l.max_fragment_input_components = 64;
    l.max_fragment_output_attachments = 8;
    l.max_color_attachments = 8;
    l.min_texel_offset = -8;
    l.max_texel_offset = 7;
    l.min_texel_gather_offset = -8;
    l.max_texel_gather_offset = 7;
    let one = vk::SampleCountFlags::from_raw(1);
    l.framebuffer_color_sample_counts = one;
    l.framebuffer_depth_sample_counts = one;
    use vk::{Format as F, FormatFeatureFlags as B};
    for f in vertex_formats() {
        d.formats.formats.insert(
            f,
            FormatProperties::from_legacy(B::empty(), B::empty(), B::VERTEX_BUFFER),
        );
    }
    for f in [
        F::R8G8B8A8_UNORM,
        F::B8G8R8A8_UNORM,
        F::R8G8B8A8_SRGB,
        F::B8G8R8A8_SRGB,
        F::R8_UNORM,
        F::R8G8_UNORM,
        F::R16_UNORM,
        F::R16_SFLOAT,
        F::R16G16_UNORM,
        F::R16G16_SFLOAT,
        F::R32_SFLOAT,
        F::A2B10G10R10_UNORM_PACK32,
        F::A2R10G10B10_UNORM_PACK32,
        F::B10G11R11_UFLOAT_PACK32,
        F::R16G16B16A16_UNORM,
        F::R16G16B16A16_SFLOAT,
        F::R32G32B32A32_SFLOAT,
        F::D32_SFLOAT,
        // Depth and stencil in one picture, and whole numbers (Apple's OpenGL, Firefox).
        F::D24_UNORM_S8_UINT,
        F::R8_UINT, F::R8_SINT, F::R8G8_UINT, F::R8G8_SINT, F::R8G8B8A8_UINT, F::R8G8B8A8_SINT,
        F::R16_UINT, F::R16_SINT, F::R16G16_UINT, F::R16G16_SINT, F::R16G16B16A16_UINT, F::R16G16B16A16_SINT,
        F::R32_UINT, F::R32_SINT, F::R32G32_UINT, F::R32G32_SINT, F::R32G32B32A32_UINT, F::R32G32B32A32_SINT,
    ] {
        let whole = format!("{f:?}").ends_with("INT") && f != F::D24_UNORM_S8_UINT;
        let mut flags = if matches!(f, F::D32_SFLOAT | F::D24_UNORM_S8_UINT) {
            B::DEPTH_STENCIL_ATTACHMENT
        } else if whole {
            B::COLOR_ATTACHMENT | B::SAMPLED_IMAGE
        } else {
            B::COLOR_ATTACHMENT
                | B::COLOR_ATTACHMENT_BLEND
                | B::SAMPLED_IMAGE
                | B::SAMPLED_IMAGE_FILTER_LINEAR
        };
        // tvk_format.c marks these N (render and sample, no fixed-function blending).
        if matches!(f, F::R16_UNORM | F::R16G16_UNORM | F::R16G16B16A16_UNORM) {
            flags = B::COLOR_ATTACHMENT | B::SAMPLED_IMAGE | B::SAMPLED_IMAGE_FILTER_LINEAR;
        }
        if matches!(f, F::R8G8B8A8_UNORM | F::B8G8R8A8_UNORM | F::R8_UNORM |
                       F::R8G8_UNORM | F::R16_SFLOAT | F::R32_SFLOAT | F::R16G16B16A16_SFLOAT |
                       F::R16G16_SFLOAT | F::R32G32_SFLOAT | F::R32G32B32A32_SFLOAT) {
            flags |= B::STORAGE_IMAGE;
        }
        let mut p = FormatProperties::from_legacy(
            B::empty(),
            flags,
            // This insert replaces the entry made above: keep the vertex bit.
            if vertex_formats().contains(&f) {
                B::VERTEX_BUFFER
            } else {
                B::empty()
            },
        );
        p.color_attachment_sample_counts = one;
        d.formats.formats.insert(f, p);
    }
    Ok(Device::from_queries(d)?.with_tesla_fixed_bindings(true))
}
