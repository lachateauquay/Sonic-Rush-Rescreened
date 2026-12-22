"""GLES 3.1 adaptation of the pinned melonDS compute rasterizer."""
from pathlib import Path
import re


def texture_uploads(source):
    """Identify distinct A-to-LCDC transfers between GX texture samples."""
    anchor = "    apply_map(bank, g_cnt[bank], false);"
    if source.count(anchor) != 1:
        raise ValueError("Unexpected VRAM remap implementation")
    return source.replace("void nds_vram_map(unsigned bank, uint8_t value) {", """
static uint64_t slotZeroUpload;
namespace melonDS {
uint64_t nds_slot_zero_upload() { return slotZeroUpload; }
}
void nds_vram_map(unsigned bank, uint8_t value) {""").replace(anchor, """
    if (bank == 0 && g_cnt[0] == 0x83 && next == 0x80 && g_texture[0] == 1)
        ++slotZeroUpload;
""" + anchor)


def texture_handoff(source):
    """Keep the submitted GX texture for one refresh per distinct upload."""
    anchor = "    g_texture_flat_gen = gen;"
    copy = "    nds_vram_copy_texture(fresh);"
    if source.count(anchor) != 1 or source.count(copy) != 1:
        raise ValueError("Unexpected texture cache implementation")
    return source.replace(anchor, """    // Adjacent frames may both sample LCDC despite a complete
    // remap and new upload between them. Count transfers, not frames.
    extern uint64_t nds_slot_zero_upload();
    static uint64_t lastUpload = 0;
    const auto upload = nds_slot_zero_upload();
    static bool hadBankA = false;
    const bool exclusive = (nds_vramcnt(1) & 0x9f) != 0x83 &&
                           (nds_vramcnt(2) & 0x9f) != 0x83 &&
                           (nds_vramcnt(3) & 0x9f) != 0x83;
    const bool retain = g_texture_flat_gen && hadBankA && exclusive && upload != lastUpload &&
                        nds_vramcnt(0) == 0x80 && GPU3D.RenderNumPolygons;
    lastUpload = upload;
    hadBankA = retain || (exclusive && nds_vramcnt(0) == 0x83);
    // Force a fresh check while keeping zero reserved for renderer resets.
    g_texture_flat_gen = retain ? ~uint64_t{0} : gen;""").replace(copy, copy + """
    if (retain) std::memcpy(fresh, VRAMFlat_Texture, 0x20000);""")


def patch_compute(runner):
    here = Path("recomp").resolve()
    shaders = Path("build/recomp/shaders").resolve()
    if not (shaders / "android_shaders.inc").exists():
        raise SystemExit("Run wsl python3 recomp/shaders.py first")
    vendor = runner / "vendor/melonds"
    with (runner / "Rush05Runner.cmake").open("a") as f:
        f.write(f"""
target_sources(nds_runner PRIVATE
    vendor/melonds/GPU3D_Compute.cpp vendor/melonds/GPU3D_Texcache.cpp
    vendor/melonds/GPU3D_TexcacheOpenGL.cpp vendor/melonds/xxhash/xxhash.c
    src/melonds_compute/GPU_OpenGL.cpp "{here.as_posix()}/compute.cpp")
target_compile_options(nds_runner PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:-DNDS_HAVE_COMPUTE_RENDERER=1;-I${{CMAKE_CURRENT_SOURCE_DIR}}/src/melonds_compute;-I{here.as_posix()};-I{shaders.as_posix()}>")
target_link_libraries(nds_runner PRIVATE EGL GLESv3)
""")

    def read(path):
        orig = path.with_suffix(".android-base")
        if not orig.exists():
            orig.write_bytes(path.read_bytes())
        return orig.read_text(encoding="utf8")

    vram = runner / "src/vram.cpp"
    vram.write_text(texture_uploads(read(vram)), encoding="utf8")

    # Equal rounded W values select linear attribute interpolation, but the
    # higher precision Z endpoints can still differ after Y interpolation.
    # InterpolateZ reads yfactor in W-buffer mode even for those spans.
    # Compute it in SetX for both modes to avoid reading uninitialized storage.
    p = vendor / "GPU3D_Soft.h"
    soft = read(p).replace("void StopRenderThread();", """void StopRenderThread();
public:
    void RenderTile(const GPU& gpu, Polygon** list, int n) {
        ClearBuffers(gpu);
        RenderPolygons(gpu,false,list,n);
    }
private:""")
    geom = vendor / "GPU3D.cpp"
    src = read(geom)
    # A presentation-only expansion must not change the game's BOX_TEST.
    box = 'cube[i].Position[0] = ExpandClipX(cube[i].Position[0], RenderWidth,'
    assert src.count(box)==1
    src = src.replace(box,box.replace('RenderWidth','256'))
    # Reuse the pinned renderer's polygon attributes, depth and W normalization.
    start = src.index("    poly->Attr = CurPolygonAttr;")
    attrs = src[start:src.index("    if (!poly->Translucent) NumOpaquePolygons++;",start)]
    start = src.index("    // determine bounds of the polygon",start)
    bounds = src[start:src.index("    if (PolygonMode >= 2)",start)]
    (shaders / "margin_setup.inc").write_text(
        attrs.replace("perspective_projection","false")+bounds.replace("RenderWidth","256"))
    for anchor, before in [
        ('#include "GPU3D_Soft.h"', '#include "margins.hpp"'),
        ('bool ClipCoordsEqual(', '#include "margins.inc"'),
        ('    nverts = ClipPolygon<true>(*this,', """    // Only new strip vertices need projection. Reused ones were already scaled.
    // Leave headroom on the high arc between Altitude Limit and Dead Line.
    // Limit the projection adjustment to opaque map geometry, before clipping.
    if (margins::mapInsetY && ((CurPolygonAttr>>16)&31)==31 &&
        Viewport[4]==256 && Viewport[5]==192) {
        for(int i=clipstart;i<nverts;i++) {
            auto& p=clippedvertices[i].Position;
            p[1]-=s32(int64_t(p[3])*margins::mapInsetY/96);
        }
    }
    if (margins::resultsInset && Viewport[4]==256 && Viewport[5]==192) {
        // Reserve room for the victory spin before clipping to the native LCD.
        for(int i=clipstart;i<nverts;i++) {
            auto& p=clippedvertices[i].Position;
            p[0]-=s32(int64_t(p[3])*margins::resultsInset/128);
        }
    }
    // Leave headroom for the confirmation jump before the DS clips the
    // orthographic models. Scale about the shoe line (y=144), keeping
    // the 2D selector and the guest animation untouched.
    if (margins::characterSelect && Viewport[4]==256 && Viewport[5]==192) {
        for(int i=clipstart;i<nverts;i++) {
            auto& p=clippedvertices[i].Position;
            p[0]=s32(int64_t(p[0])*7/8);
            p[1]=s32((int64_t(p[1])*14-p[3])/16);
        }
    }
    if (margins::bossScale < 100 && (ClipMatrix[3] || ClipMatrix[7] || ClipMatrix[11]) &&
        Viewport[4]==256 && Viewport[5]==192) {
        for(int i=clipstart;i<nverts;i++)
            for(int axis=0;axis<2;axis++)
                clippedvertices[i].Position[axis]=s32(int64_t(clippedvertices[i].Position[axis])*margins::bossScale/100);
    }
    if (margins::active && !Viewport[0] && !Viewport[3] && Viewport[4]==256 && Viewport[5]==192)
        border::capture(*this,clippedvertices,nverts,CurPolygonAttr,TexParam,TexPalette,FlushAttributes,facingview);"""),
        ('                RenderNumPolygons = NumPolygons;', '                border::latch(FlushAttributes);'),
    ]:
        assert src.count(anchor)==1, anchor
        src = src.replace(anchor,before+"\n"+anchor)
    geom.write_text(src.replace("CurrentRenderer->RenderFrame(gpu);",
                                "{ margins::Timer timer{margins::renderer}; CurrentRenderer->RenderFrame(gpu); }\n    border::render(gpu);"),encoding="utf8")
    assert soft.count("if (xdiff != 0 && !linear)") == 1
    p.write_text(soft.replace("if (xdiff != 0 && !linear)", "if (xdiff != 0)"), encoding="utf8")

    p = vendor / "PlatformOGL.h"
    p.write_text(read(p).replace('#include MELONDS_GL_HEADER','#include "android_gl.hpp"'))
    p = vendor / "GPU3D_TexcacheOpenGL.cpp"
    s = read(p).replace("    glTexStorage3D(", """    glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexStorage3D(""")
    p.write_text(s,encoding="utf8")
    p = vendor / "GPU3D_Compute.cpp"
    s = read(p)
    # Eight 32-bit success masks per native scanline span, one owner per pixel.
    s = s.replace("sizeof(SpanSetupX)*maxYSpanIndices", "(sizeof(SpanSetupX)+32)*maxYSpanIndices")
    s = s.replace("4*3*2*ScreenWidth*ScreenHeight", "4*7*ScreenWidth*ScreenHeight")
    # Right edges are adjusted once in the span shader, including zero-width lines.
    s = s.replace("        span->DxInitial = -0x40000;\n        x0--;", "        span->DxInitial = 0;")
    s = s.replace("        if (side) span->XMin--;", "")
    # Carry facing in the unused high bit for equal-depth tests.
    s = s.replace("RenderPolygons[i].Attr = polygon->Attr;",
                  "RenderPolygons[i].Attr = (polygon->Attr & 0x7fffffffu) | (polygon->FacingView ? 0u : 0x80000000u);")
    # Match the pinned SoftRenderer's Y-based attribute interpolation.
    s = s.replace("else if (ylen == xlen)", "else if (ylen == xlen && xlen != 1)")
    s = s.replace("    if (span->I0 != span->I1)", """    int bias = (span->Increment >= 0x40000) && (side ^ negative);
    span->I0=span->Y0-bias;
    span->I1=span->Y1-bias;
    if (span->I0 != span->I1)""")
    s = re.sub(r'    glBindTexture\(GL_TEXTURE_BUFFER, YSpanIndicesTexture\);.*?glTexBuffer\(.*?;', '', s, flags=re.S)
    s = s.replace('GL_TEXTURE_BUFFER','GL_SHADER_STORAGE_BUFFER')
    s = re.sub(r'glBindImageTexture\(0, YSpanIndicesTexture, .*?;', 'glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, YSpanIndicesTextureMemory);', s)
    s = re.sub(r'glBindImageTexture\(1, LowResFramebuffer, .*?;', 'glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, PixelBuffer);', s)
    s = s.replace('glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);','glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);')
    s = s.replace('glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, nullptr);','android_submit();')
    s = s.replace('glUniform1ui(UniformIdxCurVariant,','glUniform1ui(android_uniform(shader,0),')
    s = s.replace("(float)prevTexLayer;", "float((prevTexLayer<<4) | ((polygon->TexParam>>16)&15));")
    s = re.sub(r"                if \(variants\[i\].Texture != 0\)\s+glUniform2f\(.*?;", "", s, flags=re.S)
    s = s.replace('    glUseProgram(ShaderFinalPass[finalPassShader]);','    android_dispatch_stats(gpu.GPU3D.RenderNumPolygons, numVariants);\n    glUseProgram(ShaderFinalPass[finalPassShader]);')
    p.write_text(s, encoding='utf8')
    p = runner / "src/gpu3d.cpp"
    s = texture_handoff(read(p)).replace('glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);','glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);')
    s = s.replace('    g_compute_shader_setup_failed = false;', '''    if(render_width!=256 || g_internal_scale!=1 || g_pc_raster_height>192) return false;
    g_compute_shader_setup_failed = false;''')
    # The final pass writes PixelBuffer directly. A read mapping waits for
    # completion and the runner checks map and GL failures when consuming it.
    start = s.index("    // Order the compute shader",s.index("void compute_submit_readback()"))
    end = s.index("    g_compute_readback_pending = true;",start)
    s = s[:start] + """    renderer.PrepareCaptureFrame();
    glFlush();
    g_compute_rendered_frame = false;
    if (profiling()) {
        profile_add(g_gpu3d_profile.compute_submit_ns, start);
        profile_add(g_gpu3d_profile.compute_sync_ns, start);
        ++g_gpu3d_profile.compute_submit_calls;
    }
""" + s[end:]
    s = s.replace('        mapped = glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);',
                  '        mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, frame_bytes, GL_MAP_READ_BIT);')
    s = s.replace('    compute_drop_fence();\n    g_compute_readback_pending = false;\n    const bool failed', '''    if(valid) android_compare(g_compute_frame);
    compute_drop_fence();
    g_compute_readback_pending = false;
    const bool failed''')
    s = s.replace('        g_nds.GPU.GPU3D.VCount215(g_nds.GPU);', '''        g_nds.GPU.GPU3D.VCount215(g_nds.GPU);
        if(g_nds.GPU.GPU3D.IsRendererAccelerated()) android_reference(g_nds.GPU);''')
    # Start the pack at VCount215, but map it only after the host-only
    # scenery pass. Never display a previous frame or delay a capture.
    s = '#include "margins.hpp"\n' + s
    mark = '        const bool drain_pending = same_frame || !g_display_readback_latency;'
    assert s.count(mark) == 1
    s = s.replace(mark, mark + """
        if (margins::active && same_frame && g_compute_readback_pending &&
            !g_compute_rendered_frame && !g_display_readback_latency) return;""")
    mark = 'void nds_gpu3d_vcount215() {'
    assert s.count(mark) == 1
    s = s.replace(mark, """void android_finish_scanout() {
    if (g_compute_readback_pending && !g_display_readback_latency)
        compute_finish_readback();
}
""" + mark + """
    // Drain a skipped scanout before reusing the compute output buffer.
    android_finish_scanout();""")
    p.write_text(s, encoding='utf8')
