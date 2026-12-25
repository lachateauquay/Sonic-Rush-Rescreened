// Included in melonDS GPU3D.cpp. Rebuild only the host's draw list when the
// camera setting changes and the guest has not submitted a new projection.
void GPU3D::ResetArenaProjection() noexcept
{
    ArenaWriting.Clear();
    ArenaDisplay.Clear();
    ArenaProjectionActive = false;
    ArenaRasterScale = 0;
}

void GPU3D::CaptureArenaPrimitive() noexcept
{
    auto& batch = ArenaWriting;
    if (batch.overflow) return;
    constexpr size_t maxPrimitives = 8192;
    if (batch.primitives.empty())
    {
        batch.width = RenderWidth;
        batch.scale = margins::bossScale;
    }
    if (batch.primitives.size() == maxPrimitives ||
        batch.width != RenderWidth || batch.scale != margins::bossScale)
    {
        batch.overflow = true;
        return;
    }

    auto& primitive = batch.primitives.emplace_back();
    std::copy_n(TempVertexBuffer, 3 + (PolygonMode & 1), primitive.vertices);
    std::copy_n(Viewport, 6, primitive.viewport);
    primitive.mode = PolygonMode;
    primitive.stripIndex = NumConsecutivePolygons;
    primitive.attr = CurPolygonAttr;
    primitive.texture = TexParam;
    primitive.palette = TexPalette;
    primitive.flush = FlushAttributes;
    primitive.zeroDot = ZeroDotWLimit;
    primitive.perspective = ClipMatrix[3] || ClipMatrix[7] || ClipMatrix[11];
    primitive.wide = GuestWideProjection;
}

void GPU3D::UpdateArenaProjection() noexcept
{
    const auto& batch = ArenaDisplay;
    const int scale = margins::bossScale;
    const bool alternate = margins::bossArena && !batch.primitives.empty() &&
        !batch.overflow && batch.width == RenderWidth && batch.scale != scale;
    if (ArenaProjectionActive != alternate) RenderFrameIdentical = false;
    ArenaProjectionActive = alternate;
    if (!alternate || ArenaRasterScale == scale) return;

    if (!ArenaProjection) ArenaProjection = std::make_unique<GPU3D>(NDS);
    auto& raster = *ArenaProjection;
    raster.RenderWidth = RenderWidth;
    raster.CurVertexRAM = raster.VertexRAM;
    raster.CurPolygonRAM = raster.PolygonRAM;
    raster.NumVertices = raster.NumPolygons = raster.NumOpaquePolygons = 0;
    raster.LastStripPolygon = nullptr;
    // Use the same clipping, viewport transform, strip rules and sort as a
    // fresh submission. The scratch geometry never enters guest polygon RAM.
    raster.ArenaScratch = true;
    for (const auto& primitive : batch.primitives)
    {
        std::copy_n(primitive.vertices, 3 + (primitive.mode & 1), raster.TempVertexBuffer);
        std::copy_n(primitive.viewport, 6, raster.Viewport);
        raster.PolygonMode = primitive.mode;
        raster.NumConsecutivePolygons = primitive.stripIndex;
        if (!primitive.stripIndex) raster.LastStripPolygon = nullptr;
        raster.CurPolygonAttr = primitive.attr;
        raster.TexParam = primitive.texture;
        raster.TexPalette = primitive.palette;
        raster.FlushAttributes = primitive.flush;
        raster.ZeroDotWLimit = primitive.zeroDot;
        raster.ClipMatrix[3] = primitive.perspective;
        raster.GuestWideProjection = primitive.wide;
        raster.SubmitPolygon();
    }
    raster.SortRenderPolygons(batch.sortAttributes);
    raster.RenderNumPolygons = raster.NumPolygons;
    ArenaRasterScale = scale;
    RenderFrameIdentical = false;
}
