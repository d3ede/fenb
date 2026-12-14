// Benchmark only. Keep transparent quads in their original order, including
// the diagonal of each fan. Never combine across material or blend changes.
class ParticleInstances {
    struct Instance { D3DMATRIX world; DWORD color; };
    struct Run { UINT first, count; Fan material; };
    Com<IDirect3DVertexBuffer9> quad, transforms;
    Com<IDirect3DIndexBuffer9> triangles;
    Com<IDirect3DVertexDeclaration9> declaration;
    Com<IDirect3DVertexShader9> shader;
    std::vector<Run> runs;
    std::vector<Instance> instances;

  public:
    ParticleInstances(IDirect3DDevice9 *d, const Scene &scene, UINT density) {
        D3DCAPS9 caps{};
        check(d->GetDeviceCaps(&caps),"particle caps");
        if(caps.VertexShaderVersion<D3DVS_VERSION(3,0) || !(caps.DevCaps2&D3DDEVCAPS2_STREAMOFFSET))
            throw std::runtime_error("Particle instances require VS 3.0 and stream offsets");
        const char source[]=R"(
            row_major float4x4 view:register(c0);
            row_major float4x4 projection:register(c4);
            struct Output { float4 position:POSITION; float2 uv:TEXCOORD0; float4 tint:COLOR0; float fog:FOG; };
            Output main(float3 p:POSITION,float2 uv:TEXCOORD0,float4 x:TEXCOORD1,float4 y:TEXCOORD2,
                        float4 z:TEXCOORD3,float4 w:TEXCOORD4,float4 color:COLOR0){
                Output o;
                float4 eye=mul(p.x*x+p.y*y+p.z*z+w,view);
                o.position=mul(eye,projection);
                o.uv=uv;
                o.tint=color;
                o.fog=saturate((160-abs(eye.z))/112);
                return o;
            })";
        const auto lib=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto compile=lib?reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(lib,"D3DCompile")):nullptr;
        if(!compile)throw std::runtime_error("Missing system shader compiler");
        Com<ID3DBlob> code,errors;
        const auto hr=compile(source,sizeof(source)-1,nullptr,nullptr,nullptr,"main","vs_3_0",0,0,
                              code.out(),errors.out());
        if(errors.p)std::fprintf(stderr,"%s",static_cast<const char*>(errors->GetBufferPointer()));
        check(hr,"particle shader compilation");
        check(d->CreateVertexShader(static_cast<DWORD*>(code->GetBufferPointer()),shader.out()),"particle VS");
        code.out();errors.out();FreeLibrary(lib);
        const D3DVERTEXELEMENT9 layout[]={
            {0,0,D3DDECLTYPE_FLOAT3,0,D3DDECLUSAGE_POSITION,0},
            {0,12,D3DDECLTYPE_FLOAT2,0,D3DDECLUSAGE_TEXCOORD,0},
            {1,0,D3DDECLTYPE_FLOAT4,0,D3DDECLUSAGE_TEXCOORD,1},
            {1,16,D3DDECLTYPE_FLOAT4,0,D3DDECLUSAGE_TEXCOORD,2},
            {1,32,D3DDECLTYPE_FLOAT4,0,D3DDECLUSAGE_TEXCOORD,3},
            {1,48,D3DDECLTYPE_FLOAT4,0,D3DDECLUSAGE_TEXCOORD,4},
            {1,64,D3DDECLTYPE_D3DCOLOR,0,D3DDECLUSAGE_COLOR,0},D3DDECL_END()};
        check(d->CreateVertexDeclaration(layout,declaration.out()),"particle layout");
        const WORD order[]={0,1,2,0,2,3};
        check(d->CreateVertexBuffer(sizeof(Quad),D3DUSAGE_WRITEONLY,0,D3DPOOL_DEFAULT,quad.out(),nullptr),"quad");
        upload(quad.p,Quad,sizeof(Quad));
        check(d->CreateIndexBuffer(sizeof(order),D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,
                                   triangles.out(),nullptr),"particle indices");
        upload(triangles.p,order,sizeof(order));
        for(UINT layer=0;layer<density;++layer) {
            for(UINT i=0;i<scene.fans.size();++i) {
                const auto &f=scene.fans[i];
                auto same=[&](const Fan &a){
                    return f.texture==a.texture && f.source==a.source && f.dest==a.dest && f.fog==a.fog;
                };
                if(runs.empty() || !same(runs.back().material))runs.push_back({UINT(instances.size()),0,f});
                ++runs.back().count;
                auto world=f.world;
                world._41+=layer*.55f;
                instances.push_back({world,0x88ffffffu+(DWORD(i%24)<<24)});
            }
        }
        check(d->CreateVertexBuffer(UINT(instances.size()*sizeof(Instance)),D3DUSAGE_DYNAMIC|D3DUSAGE_WRITEONLY,0,
                                    D3DPOOL_DEFAULT,transforms.out(),nullptr),"particle instances");
    }
    UINT calls() const { return UINT(runs.size()); }
    void render(IDirect3DDevice9 *d,const Scene &scene,const Resources &resources) const {
        // Charge the upload every frame even though this fixture is stationary.
        upload(transforms.p,instances.data(),UINT(instances.size()*sizeof(Instance)),D3DLOCK_DISCARD);
        check(d->SetVertexDeclaration(declaration),"instance layout");
        check(d->SetVertexShader(shader),"instance shader");
        check(d->SetVertexShaderConstantF(0,&scene.view._11,4),"instance view");
        check(d->SetVertexShaderConstantF(4,&scene.projection._11,4),"instance projection");
        check(d->SetIndices(triangles),"instance indices");
        check(d->SetStreamSource(0,quad,0,sizeof(Card)),"instance corners");
        check(d->SetStreamSourceFreq(1,D3DSTREAMSOURCE_INSTANCEDATA|1),"instance divisor");
        check(d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_DIFFUSE),"per-instance opacity");
        for(const auto &run:runs) {
            auto &fan=run.material;
            check(d->SetRenderState(D3DRS_SRCBLEND,fan.source),"instance blend");
            check(d->SetRenderState(D3DRS_DESTBLEND,fan.dest),"instance blend");
            check(d->SetRenderState(D3DRS_FOGENABLE,fan.fog),"instance fog");
            check(d->SetTexture(0,resources.textures[fan.texture]),"instance atlas");
            check(d->SetStreamSourceFreq(0,D3DSTREAMSOURCE_INDEXEDDATA|run.count),"instance count");
            check(d->SetStreamSource(1,transforms,run.first*sizeof(Instance),sizeof(Instance)),"instance records");
            check(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,4,0,2),"instance draw");
        }
        check(d->SetStreamSourceFreq(1,1),"restore instance divisor");
        check(d->SetStreamSourceFreq(0,1),"restore instance count");
        check(d->SetStreamSource(1,nullptr,0,0),"release instance stream");
        check(d->SetVertexShader(nullptr),"end instance shader");
        check(d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_TFACTOR),"restore opacity");
        check(d->SetRenderState(D3DRS_TEXTUREFACTOR,instances.back().color),"last particle opacity");
        check(d->SetTransform(D3DTS_WORLD,&instances.back().world),"last particle transform");
    }
};
