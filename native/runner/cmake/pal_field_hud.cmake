include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/pinned_patch.cmake")

function(drakengard_hud_owner variable callee call resume widget)
    set(code "${${variable}}")
    set(entry "    if (!runtime->dispatchGuestBranch(rdram, ctx, 0x${callee}u, 0x${call}u, 0x${resume}u,")
    string(TOLOWER "${resume}" lower_resume)
    set(exit "label_${lower_resume}:\n")
    drakengard_replace_pinned(code "${entry}"
        "    drakengard::palHud::begin(rdram, GPR_U32(ctx, 4), GPR_U32(ctx, 29), 0x${resume}u, drakengard::PalHudWidget::${widget});\n${entry}"
        "PAL ${widget} producer call")
    drakengard_replace_pinned(code "${exit}"
        "${exit}    drakengard::palHud::finish(rdram, GPR_U32(ctx, 29), 0x${resume}u);\n"
        "PAL ${widget} producer return")
    set(${variable} "${code}" PARENT_SCOPE)
endfunction()

function(drakengard_prepare_pal_field_hud source_variable output_directory)
    set(result)
    set(owner_count 0)
    foreach(source IN LISTS ${source_variable})
        get_filename_component(name "${source}" NAME)
        if(NOT name MATCHES "^fn_(001409E8|0019B79C|002BDDBC|002B7220|002A6708)_")
            list(APPEND result "${source}")
            continue()
        endif()
        math(EXPR owner_count "${owner_count}+1")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
        file(READ "${source}" code)
        if(name STREQUAL "fn_001409E8_0x1409e8.cpp")
            drakengard_hud_owner(code 2B7220 1415F0 1415F8 Radar)
            drakengard_hud_owner(code 2BAB40 141770 141778 Vitality)
            drakengard_hud_owner(code 2BBB18 141784 14178C Weapon)
        elseif(name STREQUAL "fn_0019B79C_0x19b79c.cpp")
            drakengard_hud_owner(code 2BA38C 19B7E4 19B7EC Dialogue)
            drakengard_hud_owner(code 2B95DC 19B804 19B80C Dialogue)
        elseif(name STREQUAL "fn_002BDDBC_0x2bddbc.cpp")
            drakengard_hud_owner(code 2BDEC0 2BDE84 2BDE8C Counter)
        elseif(name STREQUAL "fn_002B7220_0x2b7220.cpp")
            set(edge "    // 0x2b72d0: 0x26c59250")
            drakengard_replace_pinned(code "${edge}" "    drakengard::palHud::radarGeometry(rdram);\n${edge}"
                "PAL radar after world markers")
        else()
            set(edge [=[    ctx->pc = 0x2a6b9cu;
    WRITE64(ADD32(GPR_U32(ctx, 6), 32), GPR_U64(ctx, 4));
    // 0x2a6ba0: 0xfcc50030  sd          $a1, 0x30($a2)
    ctx->pc = 0x2a6ba0u;
    WRITE64(ADD32(GPR_U32(ctx, 6), 48), GPR_U64(ctx, 5));]=])
            drakengard_replace_pinned(code "${edge}" [=[    {
        const auto fieldText = drakengard::palHud::glyphOwner(rdram, GPR_U32(ctx, 29));
        ctx->pc = 0x2a6b9cu;
        const uint64_t first = GPR_U64(ctx, 4);
        WRITE64(ADD32(GPR_U32(ctx, 6), 32), fieldText ? drakengard::palHud::glyphVertex(first, *fieldText) : first);
        ctx->pc = 0x2a6ba0u;
        const uint64_t last = GPR_U64(ctx, 5);
        WRITE64(ADD32(GPR_U32(ctx, 6), 48), fieldText ? drakengard::palHud::glyphVertex(last, *fieldText) : last);
    }]=] "PAL field glyph XYZF2 stores")
        endif()
        set(output "${output_directory}/${name}")
        file(CONFIGURE OUTPUT "${output}" CONTENT "#include \"${REPO_ROOT}/native/runner/pal_field_hud.h\"\n${code}" @ONLY)
        list(APPEND result "${output}")
    endforeach()
    if(NOT owner_count EQUAL 5)
        message(FATAL_ERROR "Expected all PAL field HUD producers")
    endif()
    set(${source_variable} "${result}" PARENT_SCOPE)
endfunction()
