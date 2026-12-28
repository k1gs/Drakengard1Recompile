include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/pinned_patch.cmake")

# Adapt only the PAL field camera. The shared perspective constructor is
# also called for other render targets. The first-party adapter leaves their
# matrix, the actor transforms, GS viewport, near/far and vertical FOV alone.
function(drakengard_prepare_pal_world_camera source_variable output_directory)
    set(elf "${REPO_ROOT}/work/extracted-001/SLES_523.22")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${elf}")
    file(SHA256 "${elf}" hash)
    if(NOT hash STREQUAL "065a94591d295bb936a8dca92e722c3bd72cd05848c7274b26d572b0f782e918")
        message(FATAL_ERROR "The field camera requires the verified European ELF")
    endif()
    set(prepared)
    set(owners)
    foreach(path IN LISTS ${source_variable})
        get_filename_component(name "${path}" NAME)
        if(NOT name MATCHES "^fn_(00300FB8|0012A020|00264820|0019D760)_")
            list(APPEND prepared "${path}")
            continue()
        endif()
        list(APPEND owners "${name}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
        file(READ "${path}" code)
        if(name STREQUAL "fn_00300FB8_0x300fb8.cpp")
            drakengard_replace_pinned(code
                [=[    ctx->pc = 0x30102cu;
    // NOP]=]
                [=[    ctx->pc = 0x30102cu;
    drakengard::palWorldCameraReceipt.begin(rdram, GPR_U32(ctx, 16), GPR_U32(ctx, 31), GPR_U32(ctx, 29));
    if (drakengard::wideGamePicture() && drakengard::palFieldProjectionCall(GPR_U32(ctx, 16), GPR_U32(ctx, 31))) {
        const float originalX = ctx->f[24];
        ctx->f[24] = FPU_MUL_S(originalX, drakengard::palWideProjectionScale);
        drakengard::reportPalCameraChange(drakengard::PalCameraChange::Projection, originalX, ctx->f[24], ctx->f[23]);
    }]=] "European field projection scale")
            drakengard_replace_pinned(code
                "    // 0x301094: 0xdfb00040"
                "    drakengard::palWorldCameraReceipt.finish(rdram, GPR_U32(ctx, 16), GPR_U32(ctx, 31), GPR_U32(ctx, 29));\n    // 0x301094: 0xdfb00040"
                "European field projection completion")
        elseif(name STREQUAL "fn_0012A020_0x12a020.cpp")
            drakengard_replace_pinned(code
                "    // 0x12a0b4: 0x3c0143f0"
                [=[    if (GPR_U32(ctx, 16) == drakengard::palFieldCamera && drakengard::wideGamePicture()) {
        const float originalWidth = ctx->f[1];
        ctx->f[1] = drakengard::palWideCameraWidth;
        drakengard::reportPalCameraChange(drakengard::PalCameraChange::FrustumWidth, originalWidth, ctx->f[1], 480.0f);
    }
    // 0x12a0b4: 0x3c0143f0]=] "European world frustum width")
        elseif(name STREQUAL "fn_00264820_0x264820.cpp")
            drakengard_replace_pinned(code
                "    // 0x264988: 0x44060000"
                [=[    if (GPR_U32(ctx, 4) == drakengard::palRenderCamera && drakengard::wideGamePicture()) {
        const float originalWidth = ctx->f[1];
        ctx->f[1] = drakengard::palWideCameraHalfWidth;
        drakengard::reportPalCameraChange(drakengard::PalCameraChange::HorizontalAngle, originalWidth, ctx->f[1], 240.0f);
    }
    // 0x264988: 0x44060000]=] "European horizontal culling angle")
        else()
            drakengard_replace_pinned(code
                [=[        WRITE64(ADD32(GPR_U32(ctx, 4), 56), GPR_U64(ctx, 2));
        ctx->in_delay_slot = false;]=]
                [=[        WRITE64(ADD32(GPR_U32(ctx, 4), 56), GPR_U64(ctx, 2));
        drakengard::recordFieldCameraBinding(drakengard::palWorldCameraReceipt.bound(rdram, GPR_U32(ctx, 6), GPR_U32(ctx, 7), jumpTarget));
        ctx->in_delay_slot = false;]=] "European rendering camera binding")
        endif()
        set(output "${output_directory}/${name}")
        file(CONFIGURE OUTPUT "${output}" CONTENT "#include \"${REPO_ROOT}/native/runner/pal_world_camera.h\"\n${code}" @ONLY)
        list(APPEND prepared "${output}")
    endforeach()
    list(REMOVE_DUPLICATES owners)
    list(LENGTH owners count)
    if(NOT count EQUAL 4)
        message(FATAL_ERROR "Expected all four field camera owners")
    endif()
    set("${source_variable}" "${prepared}" PARENT_SCOPE)
endfunction()
