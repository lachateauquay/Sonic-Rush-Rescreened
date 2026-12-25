// The scanout adapter binds one latched runner row to its WorldFrame.
// Keep this inline so the worker has no virtual or indirect call per line.
static inline WorldFrame& prepare_world_line(LineJob& job,int engine,LineScratch& sc) {
    auto& world=worlds[job.buffer];
    if(engine==0 && margins::tracePlayer() && margins::visiblePlayer.valid) {
        const auto& p=margins::visiblePlayer;
        static int area=0,sumX=0,sumY=0;
        if(job.y==0) area=sumX=sumY=0;
        if(job.line3d && std::abs(job.y-p.screen[1])<32) {
            for(int x=std::max(0,p.screen[0]-30);x<std::min(256,p.screen[0]+30);++x) {
                const auto c=job.line3d[x];
                const int r=c&63,g=(c>>8)&63,b=(c>>16)&63;
                if((c&0x1f000000) && b>r+10 && b>g+8) {
                    ++area;
                    sumX+=x;
                    sumY+=job.y;
                }
            }
        }
        if(job.y==191)
            fprintf(stderr,"motion native %u %d %d %d %d %d %d %d %d %d %d\n",p.clock,
                    p.position[0],p.position[1],p.screen[0],p.screen[1],p.origin[0],p.origin[1],
                    job.screen[0],area,sumX,sumY);
    }
    if(world.width && engine==0) world.paintProjectedLine(job);
    int lcd=job.screen[engine];
    sc.actor=world.width ? world.mask[lcd][job.y] : nullptr;
    if(world.width) world.engineByRow[lcd][job.y]=engine;
    int row=job.y+world.dy[engine];
    sc.worldRow=world.width && row>=0 && row<world.height ?
        world.pixels+row*world.width : nullptr;
    sc.worldX=world.dx[engine];
    sc.worldWidth=world.width;
    sc.pauseHud=world.width && world.pauseSprites;
    sc.projected3D=world.width && world.projected3D;
    sc.worldLayers=sc.worldRow && (world.stableDecorations || sc.projected3D)
        ? world.layers+row*world.width : nullptr;
    // HUD anchors belong to the whole LCD sprite. A scanline outside
    // the camera still contributes to a relocated reward or Go! prompt.
    sc.managed=world.width && world.stableDecorations ? world.nativeSkip[engine] : nullptr;
    sc.demoRow=false;
    if(!world.width && world.bossDemo) {
        sc.managed=world.nativeSkip[engine];
        sc.demoRow=engine==0 && world.demoRow(job,sc.actors);
    }
    sc.traceOwners=sc.worldLayers && !world.traceOwners.empty()
        ? world.traceOwners.data()+row*world.width : nullptr;
    return world;
}
