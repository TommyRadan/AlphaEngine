# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests of rendering_engine/, one file per area; tests/CMakeLists.txt adds this
# directory.
target_sources(alpha_tests PRIVATE
    acceleration_structure_tests.cpp
    ambient_occlusion_tests.cpp
    area_light_sampling_tests.cpp
    asset_cache_guid_tests.cpp
    atmosphere_tests.cpp
    baked_lighting_tests.cpp
    bindless_tests.cpp
    clouds_tests.cpp
    cluster_geometry_tests.cpp
    cluster_lod_tests.cpp
    cluster_page_residency_tests.cpp
    cluster_page_streamer_tests.cpp
    cluster_streaming_tests.cpp
    coordinate_convention_tests.cpp
    cull_plan_tests.cpp
    d3d12_breadcrumbs_tests.cpp
    d3d12_copy_footprint_tests.cpp
    d3d12_deferred_releases_tests.cpp
    d3d12_mesh_dispatch_tests.cpp
    debug_draw_tests.cpp
    decal_tests.cpp
    depth_of_field_tests.cpp
    dynamic_irradiance_tests.cpp
    display_output_tests.cpp
    display_tests.cpp
    draw_data_tests.cpp
    draw_records_tests.cpp
    draw_sort_tests.cpp
    draw_state_tests.cpp
    film_effects_tests.cpp
    foliage_tests.cpp
    frame_graph_tests.cpp
    frame_regions_tests.cpp
    fsr2_tests.cpp
    gltf_material_tests.cpp
    graphics_settings_tests.cpp
    instance_culling_tests.cpp
    lens_flare_tests.cpp
    light_cluster_tests.cpp
    light_selection_tests.cpp
    ltc_tests.cpp
    material_graph_template_tests.cpp
    material_library_tests.cpp
    material_parameters_tests.cpp
    material_records_tests.cpp
    memory_category_tests.cpp
    mesh_lod_tests.cpp
    mesh_pipeline_tests.cpp
    metal_argument_layout_tests.cpp
    metal_mesh_dispatch_tests.cpp
    morph_deformer_tests.cpp
    motion_vectors_tests.cpp
    order_independent_transparency_tests.cpp
    particle_pool_tests.cpp
    particle_system_tests.cpp
    particle_tests.cpp
    pass_view_state_tests.cpp
    pipeline_formats_tests.cpp
    pipeline_variant_tests.cpp
    procedural_sky_tests.cpp
    range_allocator_tests.cpp
    ray_traced_shadows_tests.cpp
    reflection_probe_tests.cpp
    resource_state_tests.cpp
    sampler_cache_tests.cpp
    scene_color_copy_tests.cpp
    scene_index_tests.cpp
    screen_space_reflection_tests.cpp
    shader_compiler_tests.cpp
    shader_dxil_reflection_tests.cpp
    shader_dxil_tests.cpp
    shader_library_tests.cpp
    shadow_atlas_tests.cpp
    shadow_culling_tests.cpp
    shared_sampler_tests.cpp
    sheen_tests.cpp
    slab_allocator_tests.cpp
    spirv_reflection_tests.cpp
    staging_pages_tests.cpp
    standard_material_tests.cpp
    subsurface_scattering_tests.cpp
    subsurface_tests.cpp
    taa_resolve_math_tests.cpp
    temporal_upscaler_tests.cpp
    terrain_tests.cpp
    terrain_virtual_texture_tests.cpp
    texture_residency_tests.cpp
    transient_aliasing_tests.cpp
    translucent_shadow_tests.cpp
    ui_clip_tests.cpp
    ui_document_tests.cpp
    ui_layout_tests.cpp
    ui_paint_order_tests.cpp
    upload_ring_tests.cpp
    upscaler_selection_tests.cpp
    vertex_input_tests.cpp
    view_history_tests.cpp
    view_list_tests.cpp
    virtual_shadow_map_tests.cpp
    virtual_texture_residency_tests.cpp
    virtual_texture_tests.cpp
    water_tests.cpp
)

# The tests of the optional features the build has (cmake/features.cmake).
if(ALPHAENGINE_WITH_VULKAN)
    target_sources(alpha_tests PRIVATE
        vulkan_negotiate_tests.cpp
        vulkan_translate_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_D3D12)
    target_sources(alpha_tests PRIVATE
        d3d12_display_format_tests.cpp
    )
endif()
# The Metal backend's translation to MSL is built with the backend.
if(ALPHAENGINE_WITH_METAL)
    target_sources(alpha_tests PRIVATE
        metal_shader_translate_tests.cpp
    )
endif()
