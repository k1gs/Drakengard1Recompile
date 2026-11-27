function(drakengard_prepare_p8_sprites variable)
    set(source "${${variable}}")
    set(original [=[                uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);

                const TextureCombineResult color = combineTexture(tex, r, g, b, a, tr, tg, tb, ta);
                if ((x%16)==0 && (y%4)==0) observeGsColor(state,r,g,b,a,texel,color.r,color.g,color.b,color.a);
                WritePixel(state, x, y, z1, color.r, color.g, color.b, color.a, v1.fog);]=])
    set(write [=[                WritePixel(state, x, y, z1, color.r, color.g, color.b, color.a, v1.fog);]=])
    drakengard_replace_pinned(source "${original}" "                const auto color = shadeSpriteTexel(x, y, texel);\n${write}" "GS sprite fragment output")
    string(REPLACE "${write}" "                return color;" original "${original}")
    string(REPLACE "                " "            " body "${original}")
    set(loop [=[        for (int y = drawY0; y <= drawY1; ++y)
        {
            float ty = (static_cast<float>(y - unclippedY0) + 0.5f) / spriteH;]=])
    set(fast [=[        const auto frameBase = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
        const auto frameWidth = std::max(ctx.frame.fbw, 1u);
        const auto writePageTexel = [&](int x, int y, uint32_t texel) {
            const auto color = shadeSpriteTexel(x, y, texel);
            auto* pixel = m_vram + drakengard::fastAddressByteC32(frameBase, frameWidth, x, y);
            drakengard::blendGsP8SpriteCt32(pixel, color.r, color.g, color.b, color.a, uint8_t(ctx.alpha),
                                            (state.colclamp & 1u) != 0u);
        };
        if (!drakengard::gsFragmentProbe && drakengard::drawGsP8PageSprite(batch,
                {unclippedX0, spanX, drawX0, drawX1}, {unclippedY0, spanY, drawY0, drawY1},
                fastClut, m_vram, m_texturePageCache, writePageTexel)) return;]=])
    drakengard_replace_pinned(source "${loop}"
        "        const auto shadeSpriteTexel = [&](int x, int y, uint32_t texel) {\n${body}\n        };\n${fast}\n${loop}"
        "GS indexed sprite with one cached source page")
    set(${variable} "#include \"gs_p8_page_sprite.h\"\n${source}" PARENT_SCOPE)
endfunction()
