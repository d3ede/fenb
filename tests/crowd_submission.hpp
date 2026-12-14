// Isolate the cost of recorded D3D9 triangle counts and state runs on a
// deterministic surrogate mesh. This is not a reconstruction of game buffers.
namespace submission {
struct Range { UINT first{}, count{}, base{}, vertices{}; };
struct Group { Range range; std::vector<Range> calls; };
struct Vertex { float x,y,z,nx,ny,nz,u,v,u2,v2; };

void replay(IDirect3DDevice9 *d,const Resources &resources,const char *file,
            const std::filesystem::path &output) {
    using Clock=std::chrono::steady_clock;
    std::ifstream input(file);
    std::vector<Group> groups;
    std::vector<WORD> indices;
    std::vector<Vertex> vertices;
    // 80 by 48 cells, 16 vertices per cell, two triangles per quad.
    UINT patches=0;
    for(std::string line;std::getline(input,line);) {
        std::istringstream row(line);
        Group group;
        group.range.first=UINT(indices.size());
        group.range.base=UINT(vertices.size());
        for(UINT n;row>>n;) {
            if(!n || n>32 || patches>=3840)throw std::runtime_error("Invalid terrain run");
            const WORD base=WORD(vertices.size());
            const float x=-1.f+(patches%80)*.025f,y=-1.f+(patches/80)/24.f;
            ++patches;
            for(int j=0;j<16;++j)
                vertices.push_back({x+(j%4)/120.f,y+(j/4)/72.f,.5f,0,0,1,0,0,0,0});
            group.calls.push_back({UINT(indices.size()),n,base,16});
            group.range.vertices+=16;
            group.range.count+=n;
            for(UINT k=0;k<n;++k) {
                const UINT cell=(k/2)%9;
                const WORD a=WORD(base+(cell/3)*4+cell%3);
                const WORD tri[]={a,WORD(a+4),WORD(a+1),WORD(a+1),WORD(a+4),WORD(a+5)};
                indices.insert(indices.end(),tri+3*(k%2),tri+3*(k%2)+3);
            }
        }
        if(!row.eof() || group.calls.empty())throw std::runtime_error("Invalid terrain group");
        groups.push_back(std::move(group));
    }
    if(!patches)throw std::runtime_error("No terrain calls");
    Com<IDirect3DVertexBuffer9> vb;
    Com<IDirect3DIndexBuffer9> ib;
    const UINT bytes=UINT(vertices.size()*sizeof(Vertex)),ibBytes=UINT(indices.size()*2);
    check(d->CreateVertexBuffer(bytes,D3DUSAGE_WRITEONLY,0x212,D3DPOOL_DEFAULT,vb.out(),nullptr),"trace VB");
    check(d->CreateIndexBuffer(ibBytes,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,ib.out(),nullptr),"trace IB");
    upload(vb.p,vertices.data(),bytes);
    upload(ib.p,indices.data(),ibBytes);
    const auto unit=identity();
    for(auto slot:{D3DTS_VIEW,D3DTS_PROJECTION,D3DTS_WORLD})check(d->SetTransform(slot,&unit),"trace transform");
    check(d->SetRenderState(D3DRS_LIGHTING,FALSE),"trace lighting");
    check(d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE),"trace culling");
    check(d->SetRenderState(D3DRS_ZENABLE,TRUE),"trace depth");
    check(d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1),"trace color");
    check(d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TFACTOR),"trace material");
    check(d->SetFVF(0x212),"trace layout");
    check(d->SetStreamSource(0,vb,0,sizeof(Vertex)),"trace stream");
    check(d->SetIndices(ib),"trace indices");
    auto draw=[&](const Range &r){
        check(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,r.base,r.vertices,r.first,r.count),"trace draw");
    };
    auto frame=[&](bool batch){
        check(d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff111111,1,0),"trace clear");
        check(d->BeginScene(),"trace begin");
        UINT color=0;
        for(const auto &g:groups) {
            check(d->SetRenderState(D3DRS_TEXTUREFACTOR,0xff000000|((++color*231137u)&0xffffff)),"trace step");
            if(batch)draw(g.range);
            else for(const auto &r:g.calls)draw(r);
        }
        check(d->EndScene(),"trace end");
    };
    std::ofstream csv(std::filesystem::path(output.wstring()+L".csv"));
    csv<<"run,batch,draws,triangles,frame,cpu_ms,return_ms\n";
    int run=0;
    for(char mode:std::string("ABBAABBAABBA")) {
        bool batch=mode=='B';
        for(int i=0;i<20;++i){frame(batch);check(d->Present(nullptr,nullptr,nullptr,nullptr),"trace warmup");}
        resources.wait();
        const auto start=Clock::now();
        std::array<std::array<double,2>,180> times;
        for(auto &t:times) {
            const auto begin=Clock::now();
            frame(batch);
            t[0]=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
            check(d->Present(nullptr,nullptr,nullptr,nullptr),"trace present");
            t[1]=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
        }
        resources.wait();
        const double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count()/times.size();
        printf("%d,%c,%.6f\n",run,mode,ms);
        int i=0;
        for(auto t:times)csv<<run<<','<<mode<<','<<(batch?groups.size():patches)<<','<<indices.size()/3
                            <<','<<i++<<','<<t[0]<<','<<t[1]<<'\n';
        if(run<4){
            frame(batch);resources.wait();
            capture(d,output.wstring()+L"."+std::to_wstring(run)+L".bmp");
        }
        ++run;
    }
    if(!csv)throw std::runtime_error("Cannot write trace results");
}
} // namespace submission
