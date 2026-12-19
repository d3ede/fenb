#include "trees.hpp"
#include "water.hpp"
#include "season.hpp"
#include <cstdio>
#define CHECK(x) do{if(!(x)){printf("FAIL %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(int argc,char**argv){
    WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"FENBTreeTest";
    RegisterClassW(&wc);HWND window=CreateWindowW(wc.lpszClassName,L"Tree replacement fixture",WS_OVERLAPPEDWINDOW,0,0,128,128,nullptr,nullptr,wc.hInstance,nullptr);
    Com<IDirect3D9> root;root.p=Direct3DCreate9(D3D_SDK_VERSION);CHECK(root.p);
    D3DPRESENT_PARAMETERS pp{};pp.Windowed=TRUE;pp.hDeviceWindow=window;pp.SwapEffect=D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth=pp.BackBufferHeight=128;pp.BackBufferFormat=D3DFMT_X8R8G8B8;
    Com<IDirect3DDevice9> device;CHECK(SUCCEEDED(root->CreateDevice(0,D3DDEVTYPE_HAL,window,D3DCREATE_SOFTWARE_VERTEXPROCESSING,&pp,device.out())));
    auto*d=device.p;TreeFX trees(d);Settings settings;CHECK(!settings.trees);settings.trees=true;
    D3DMATRIX projection{};projection._11=projection._22=1;projection._33=1.01f;projection._34=1;projection._43=-.101f;
    CHECK(SUCCEEDED(d->SetTransform(D3DTS_PROJECTION,&projection)));d->SetFVF(0x112);d->SetRenderState(D3DRS_ZENABLE,TRUE);
    d->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_POINT);d->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
    const auto *firstBark = std::find_if(std::begin(TreeAssets), std::end(TreeAssets), [](const TreeAsset &asset) {
        return asset.kind == VegetationKind::Bark && asset.format == D3DFMT_DXT1;
    });
    CHECK(firstBark != std::end(TreeAssets));
    const auto &bark=TreeTextures[firstBark->slot];
    const auto barkData=bark.unpack();
    CHECK(barkData);
    auto truncated=bark;
    truncated.packedSize/=2;
    CHECK(!truncated.unpack());
    Com<IDirect3DTexture9> original,second;
    CHECK(SUCCEEDED(d->CreateTexture(firstBark->width,firstBark->height,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,original.out(),nullptr)));
    CHECK(SUCCEEDED(d->CreateTexture(firstBark->width,firstBark->height,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,second.out(),nullptr)));
    D3DLOCKED_RECT lock{};CHECK(SUCCEEDED(original->LockRect(0,&lock,nullptr,0)));
    for(UINT y=0;y<firstBark->height;y++)std::fill_n((DWORD*)((BYTE*)lock.pBits+y*lock.Pitch),firstBark->width,0xff326489);
    original->UnlockRect(0);CHECK(SUCCEEDED(d->SetTexture(0,original)));
    {
        std::filesystem::path fixture=L"build/summer-fixture";
        DWORD header[32]{};header[0]=MAKEFOURCC('D','D','S',' ');header[1]=124;header[3]=firstBark->height;
        header[4]=firstBark->width;header[7]=firstBark->levels;header[19]=32;header[21]=firstBark->format;
        // Flaris uses concentric rings on the plaza, distinct from the cobbled road.
        CHECK(std::wstring_view(SummerAssets[2].file)==L"World/Texture/Obj_FLGR01.dds");
        for(const auto &asset:SummerAssets) {
            auto path=fixture/asset.file;std::filesystem::create_directories(path.parent_path());
            FILE *file=_wfopen(path.c_str(),L"wb");CHECK(file);
            CHECK(fwrite(header,1,128,file)==128);CHECK(fwrite(barkData.get(),1,bark.size,file)==bark.size);fclose(file);
        }
        SeasonFX season(d,fixture.wstring());
        Settings summer;summer.flarisSummer=true;
        CHECK(!season.begin(summer,true)); // Unknown artwork never changes.
        for(unsigned index=0;index<std::size(SummerAssets);++index) {
            const unsigned id=index+1;CHECK(SUCCEEDED(original->SetPrivateData(SeasonTag,&id,sizeof(id),0)));
            CHECK(!season.begin(summer,false));
            CHECK(season.begin(summer,true));CHECK(!season.begin(summer,true));
            Com<IDirect3DBaseTexture9> summerTexture;d->GetTexture(0,summerTexture.out());CHECK(summerTexture.p!=original.p);
            DWORD grass=0,size=4;CHECK(SUCCEEDED(summerTexture->GetPrivateData(GrassTag,&grass,&size))&&grass==SummerAssets[index].kind);
            season.end();d->GetTexture(0,summerTexture.out());CHECK(summerTexture.p==original.p);
        }
        CHECK(season.bytes()==bark.size*std::size(SummerAssets));
        summer.enabled=false;CHECK(!season.begin(summer,true));summer.enabled=true;
        summer.flarisSummer=false;CHECK(!season.begin(summer,true));
        season.invalidate();CHECK(!season.bytes());
        InvalidateWaterTag(original);DWORD value=0,size=4;CHECK(FAILED(original->GetPrivateData(SeasonTag,&value,&size)));
    }
    const auto clientDirectory=[] {
        wchar_t value[32768]{};const DWORD size=GetEnvironmentVariableW(L"FENB_TEST_CLIENT_DIRECTORY",value,std::size(value));
        return size&&size<std::size(value)?std::filesystem::path(value):std::filesystem::path{};
    }();
    if(!clientDirectory.empty()&&std::filesystem::exists(clientDirectory/L"World/Texture/flaris_winter_grass.dds")) {
        const wchar_t *names[]={L"World/Texture/flaris_winter_grass.dds",L"World/Texture/flaris_winter_cobble.dds",L"World/Texture/flaris_winter_pavers.dds",
            L"Model/Texture/flaris_winter_tree01.dds",L"Model/Texture/flaris_winter_tree02.dds",L"Model/Texture/flaris_winter_tree03.dds",L"Model/Texture/flaris_winter_arch.dds",L"Model/Texture/flaris_winter_bush.dds"};
        SeasonFX season(d,clientDirectory.wstring());Settings summer;summer.flarisSummer=true;
        for(unsigned i=0;i<std::size(SummerAssets);++i) {
            auto bytes=understory::ReadFile((clientDirectory/names[i]).wstring(),1024*1024);CHECK(bytes.size()>128);
            DWORD header[32]{};memcpy(header,bytes.data(),128);
            Com<IDirect3DTexture9> native;
            CHECK(SUCCEEDED(d->CreateTexture(header[4],header[3],1,0,D3DFORMAT(header[21]),D3DPOOL_MANAGED,native.out(),nullptr)));
            D3DLOCKED_RECT lock{};CHECK(SUCCEEDED(native->LockRect(0,&lock,nullptr,0)));
            unsigned pitch=(header[4]+3)/4*8;for(unsigned y=0;y<(header[3]+3)/4;++y)memcpy((BYTE*)lock.pBits+y*lock.Pitch,bytes.data()+128+y*pitch,pitch);
            native->UnlockRect(0);d->SetTexture(0,native);CHECK(season.begin(summer,true));
            Com<IDirect3DBaseTexture9> restored;d->GetTexture(0,restored.out());CHECK(restored.p!=native.p);
            DWORD kind=0,size=4;CHECK(SUCCEEDED(restored->GetPrivateData(GrassTag,&kind,&size))&&kind==SummerAssets[i].kind);
            if(std::wcsstr(names[i],L"winter_pavers")) {
                CHECK(std::wstring_view(SummerAssets[i].file)==L"World/Texture/Obj_FLGR01.dds");
                DWORD material=0;size=sizeof(material);
                CHECK(SUCCEEDED(restored->GetPrivateData(MaterialTag,&material,&size)));
                CHECK((material&255)==2 && (material>>8)==unsigned(WinterSurface::Paving));
                CHECK(restored->GetType()==D3DRTYPE_TEXTURE);
                D3DSURFACE_DESC info{};
                CHECK(SUCCEEDED(static_cast<IDirect3DTexture9 *>(restored.p)->GetLevelDesc(0,&info)));
                CHECK(info.Width==512&&info.Height==512);
            }
            if(i>=3&&i<6) {unsigned tree=0;size=4;CHECK(SUCCEEDED(restored->GetPrivateData(TreeTag,&tree,&size))&&tree);}
            season.end();d->GetTexture(0,restored.out());CHECK(restored.p==native.p);
        }
        season.beginFrame(false);CHECK(!season.bytes());d->SetTexture(0,original);
    }
    trees.beginFrame(true);CHECK(!trees.begin(settings));CHECK(trees.bytes()==0); // unknown uploads stay native
    unsigned id=unsigned(firstBark-TreeAssets)+1;
    original->SetPrivateData(TreeTag,&id,sizeof(id),0);second->SetPrivateData(TreeTag,&id,sizeof(id),0);
    CHECK(trees.begin(settings));Com<IDirect3DBaseTexture9> replacement;CHECK(SUCCEEDED(d->GetTexture(0,replacement.out())));
    CHECK(replacement.p&&replacement.p!=original.p);CHECK(trees.bytes()==bark.size);
    auto*tex=static_cast<IDirect3DTexture9*>(replacement.p);D3DSURFACE_DESC desc{};tex->GetLevelDesc(0,&desc);
    CHECK(desc.Width==firstBark->width&&desc.Height==firstBark->height&&desc.Format==D3DFORMAT(firstBark->format));
    CHECK(tex->GetLevelCount()==firstBark->levels);CHECK(SUCCEEDED(tex->LockRect(0,&lock,nullptr,D3DLOCK_READONLY)));
    CHECK(!memcmp(lock.pBits,barkData.get(),std::max(1u,(firstBark->width+3)/4)*8));tex->UnlockRect(0);
    CHECK(!trees.begin(settings));trees.end();Com<IDirect3DBaseTexture9> restored;d->GetTexture(0,restored.out());CHECK(restored.p==original.p);
    DWORD sampler=0;d->GetSamplerState(0,D3DSAMP_MINFILTER,&sampler);CHECK(sampler==D3DTEXF_POINT);
    d->GetSamplerState(0,D3DSAMP_ADDRESSU,&sampler);CHECK(sampler==D3DTADDRESS_CLAMP);
    d->SetTexture(0,second);CHECK(trees.begin(settings));Com<IDirect3DBaseTexture9> shared;d->GetTexture(0,shared.out());CHECK(shared.p==replacement.p);trees.end();
    settings.trees=false;CHECK(!trees.begin(settings));trees.beginFrame(false);CHECK(trees.bytes()==0);
    settings.trees=true;settings.enabled=false;CHECK(!trees.begin(settings));settings.enabled=true;
    d->SetFVF(0x104);CHECK(!trees.begin(settings));d->SetFVF(0x112);
    projection._34=0;projection._44=1;d->SetTransform(D3DTS_PROJECTION,&projection);CHECK(!trees.begin(settings));
    projection._34=1;projection._44=0;d->SetTransform(D3DTS_PROJECTION,&projection);
    CHECK(trees.begin(settings));trees.invalidate();CHECK(trees.bytes()==0);d->GetTexture(0,restored.out());CHECK(restored.p==second.p);
    CHECK(trees.begin(settings));trees.end(); // lazily recreated after reset/invalidation
    InvalidateWaterTag(second);CHECK(!trees.begin(settings));
    d->SetTexture(0,original);
    settings.treeFoliage = true;
    settings.treeAlternativeStyle=true;
    trees.invalidate();
    trees.preload(settings);
    CHECK(!trees.bytes());
    std::array<IDirect3DBaseTexture9 *,std::size(TreeTextures)> uploaded{};
    for(unsigned i=0;i<std::size(TreeAssets);i++){
        id=i+1;original->SetPrivateData(TreeTag,&id,sizeof(id),0);CHECK(trees.begin(settings,true));
        CHECK(SUCCEEDED(d->GetTexture(0,restored.out())) && restored.p!=original.p);
        auto &slot=uploaded[TreeAssets[i].slot];
        CHECK(!slot || slot==restored.p);
        if(!slot){
            const auto &asset=TreeAssets[i];
            const auto &stream=TreeTextures[asset.slot];
            const auto pixels=stream.unpack();
            auto *texture=static_cast<IDirect3DTexture9 *>(restored.p);
            CHECK(pixels && texture->GetLevelCount()==asset.levels);
            unsigned offset=0;
            for(unsigned level=0;level<asset.levels;++level){
                const unsigned rows=std::max(1u,(asset.height>>level)/4);
                const unsigned pitch=std::max(1u,(asset.width>>level)/4)*(asset.format==D3DFMT_DXT1?8:16);
                CHECK(offset+rows*pitch<=stream.size);
                CHECK(SUCCEEDED(texture->LockRect(level,&lock,nullptr,D3DLOCK_READONLY)));
                for(unsigned row=0;row<rows;++row){
                    CHECK(!memcmp(static_cast<BYTE *>(lock.pBits)+row*lock.Pitch,pixels.get()+offset,pitch));
                    offset+=pitch;
                }
                CHECK(SUCCEEDED(texture->UnlockRect(level)));
            }
            CHECK(offset==stream.size);
        }
        slot=restored.p;
        trees.end();
    }
    CHECK(std::size(TreeTextures)==112 && std::size(TreeAssets)==130);
    size_t total=0;for(const auto&a:TreeTextures)total+=a.size;CHECK(trees.bytes()==total);
    trees.beginFrame(false);CHECK(!trees.bytes());
    // Shared native textures pick two stable replacements without changing the source tag.
    settings.treeAlternativeStyle=true;
    unsigned variantCount = 0;
    for (unsigned i = 0; i < std::size(TreeAssets); ++i) {
        if (TreeAssets[i].alternate == i) continue;
        ++variantCount;
        id = i + 1;
        CHECK(SUCCEEDED(original->SetPrivateData(TreeTag, &id, sizeof(id), 0)));
        D3DMATRIX world{};
        world._11 = world._22 = world._33 = world._44 = 1;
        CHECK(SUCCEEDED(d->SetTransform(D3DTS_WORLD, &world)));
        CHECK(trees.begin(settings));
        Com<IDirect3DBaseTexture9> primary;
        CHECK(SUCCEEDED(d->GetTexture(0, primary.out())));
        trees.end();
        bool foundAlternate = false;
        for (int x = 1; x <= 64 && !foundAlternate; ++x) {
            world._41 = float(x);
            CHECK(SUCCEEDED(d->SetTransform(D3DTS_WORLD, &world)));
            CHECK(trees.begin(settings));
            Com<IDirect3DBaseTexture9> chosen;
            CHECK(SUCCEEDED(d->GetTexture(0, chosen.out())));
            trees.end();
            if (chosen.p != primary.p) {
                CHECK(trees.begin(settings));
                CHECK(SUCCEEDED(d->GetTexture(0, restored.out())) && restored.p == chosen.p);
                trees.end();
                foundAlternate = true;
            }
        }
        CHECK(foundAlternate);
        CHECK(SUCCEEDED(d->GetTexture(0, restored.out())) && restored.p == original.p);
        trees.beginFrame(false);
    }
    CHECK(variantCount == 5);
    settings.treeAlternativeStyle=false;
    CHECK(SUCCEEDED(d->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE)));
    CHECK(SUCCEEDED(d->SetRenderState(D3DRS_ALPHAREF, 128)));
    CHECK(SUCCEEDED(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE)));
    unsigned winterCount = 0, foliageCount = 0;
    CHECK(TreeFX::inFlaris(1, 7012.85f, 3410.32f));
    CHECK(!TreeFX::inFlaris(4, 7012.85f, 3410.32f));
    CHECK(!TreeFX::inFlaris(1, 4397.92f, 4189.21f));
    CHECK(!TreeFX::inFlaris(1, 7254.33f, 9155.15f));
    for (unsigned i = 0; i < std::size(TreeAssets); ++i) {
        const auto &asset = TreeAssets[i];
        id = i + 1;
        CHECK(SUCCEEDED(original->SetPrivateData(TreeTag, &id, sizeof(id), 0)));
        const bool foliage = asset.kind == VegetationKind::Foliage;
        if (foliage) {
            ++foliageCount;
            CHECK(asset.format == D3DFMT_DXT5);
        }
        settings.treeBark = !foliage;
        settings.treeFoliage = foliage;
        if (asset.flarisOnly) CHECK(!trees.begin(settings));
        CHECK(trees.begin(settings,true));
        CHECK(trees.nativeFoliage() == (foliage ? original.p : nullptr));
        Com<IDirect3DBaseTexture9> normal;
        CHECK(SUCCEEDED(d->GetTexture(0, normal.out())));
        trees.end();
        CHECK(!trees.nativeFoliage());
        CHECK(SUCCEEDED(d->GetTexture(0, restored.out())) && restored.p == original.p);
        settings.treeBark = foliage;
        settings.treeFoliage = !foliage;
        CHECK(!trees.begin(settings));
        CHECK(SUCCEEDED(d->GetTexture(0, restored.out())) && restored.p == original.p);
        settings.treeWinterFoliage = true;
        if (asset.winter != i) {
            ++winterCount;
            CHECK(!trees.begin(settings));
            CHECK(trees.begin(settings, true) && trees.nativeFoliage() == original.p);
            CHECK(SUCCEEDED(d->GetTexture(0, restored.out())) && restored.p != normal.p && restored.p != original.p);
            trees.end();
            settings.treeFoliage = true;
            CHECK(trees.begin(settings, true));
            Com<IDirect3DBaseTexture9> both;
            CHECK(SUCCEEDED(d->GetTexture(0, both.out())) && both.p == restored.p);
            trees.end();
        } else if (foliage) {
            CHECK(!trees.begin(settings, true));
        }
        settings.treeWinterFoliage = false;
    }
    CHECK(foliageCount == 81 && winterCount == 20);
    DWORD alphaState = 0;
    CHECK(SUCCEEDED(d->GetRenderState(D3DRS_ALPHATESTENABLE, &alphaState)) && alphaState == TRUE);
    CHECK(SUCCEEDED(d->GetRenderState(D3DRS_ALPHAREF, &alphaState)) && alphaState == 128);
    CHECK(SUCCEEDED(d->GetRenderState(D3DRS_ALPHABLENDENABLE, &alphaState)) && alphaState == TRUE);
    trees.beginFrame(false);
    settings.treeBark = settings.treeFoliage = true;
    CHECK(std::size(TreeStyles) == 95);
    D3DMATRIX identity{};
    identity._11=identity._22=identity._33=identity._44=1;
    CHECK(SUCCEEDED(d->SetTransform(D3DTS_WORLD,&identity)));
    for (const auto &style : TreeStyles) {
        id = style.source + 1;
        CHECK(SUCCEEDED(original->SetPrivateData(TreeTag, &id, sizeof(id), 0)));
        const SurfaceDraw target{D3DPT_TRIANGLELIST, style.firstIndex, style.triangles, 0, style.vertices, 0, true};
        auto neighbor = target;
        neighbor.vertices += 10000;
        settings.treeAlternativeStyle = true;
        CHECK(trees.begin(settings, true, target));
        Com<IDirect3DBaseTexture9> normal;
        CHECK(SUCCEEDED(d->GetTexture(0, normal.out())));
        trees.end();
        settings.treeAlternativeStyle = false;
        const bool restricted = TreeAssets[style.source].flarisOnly;
        const auto first = std::find_if(std::begin(TreeStyles), std::end(TreeStyles),
            [&](const TreeStyle &s){return s.source==style.source;});
        const auto matches = [&](unsigned replacement) {
            return restored.p != original.p && (restored.p==normal.p) ==
                   (TreeAssets[style.source].slot==TreeAssets[replacement].slot);
        };
        CHECK(trees.begin(settings, false, target) == !restricted);
        CHECK(SUCCEEDED(d->GetTexture(0, restored.out())) && (restricted ? restored.p == original.p : matches(style.replacement)));
        trees.end();
        CHECK(trees.begin(settings, true, neighbor));
        CHECK(SUCCEEDED(d->GetTexture(0, restored.out())) && matches(first->replacement));
        trees.end();
        CHECK(trees.begin(settings, true, target));
        CHECK(SUCCEEDED(d->GetTexture(0, restored.out())) && matches(style.replacement));
        auto *styled = static_cast<IDirect3DTexture9 *>(restored.p);
        const auto &asset = TreeAssets[style.replacement];
        CHECK(SUCCEEDED(styled->LockRect(0, &lock, nullptr, D3DLOCK_READONLY)));
        const unsigned bytesPerBlock = asset.format == D3DFMT_DXT1 ? 8 : 16;
        const auto expected = TreeTextures[asset.slot].unpack();
        CHECK(expected && !memcmp(lock.pBits, expected.get(), asset.width / 4 * bytesPerBlock));
        styled->UnlockRect(0);
        const bool foliage = asset.kind == VegetationKind::Foliage;
        CHECK(trees.nativeFoliage() == (foliage ? original.p : nullptr));
        trees.end();
        settings.treeBark = foliage;
        settings.treeFoliage = !foliage;
        CHECK(!trees.begin(settings, true, target));
        if (foliage) {
            settings.treeWinterFoliage = true;
            CHECK(trees.begin(settings, true, target));
            Com<IDirect3DBaseTexture9> snow;
            CHECK(SUCCEEDED(d->GetTexture(0, snow.out())) && snow.p != styled && snow.p != normal.p);
            trees.end();
            settings.treeWinterFoliage = false;
        }
        settings.treeBark = settings.treeFoliage = true;
    }
    settings.treeAlternativeStyle = false;
    trees.beginFrame(false);
    // A solid leaf cutout writes depth. A camera fade leaves depth to the
    // scene behind it and retains the cutout even if only a factor was selected.
    d->SetTexture(0,original);
    d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
    d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_GREATER);
    d->SetRenderState(D3DRS_ALPHAREF,176);
    d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE);
    d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG2);
    d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE);
    d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_TFACTOR);
    auto verifyFade=[&](bool fade) {
        DWORD write=0,op=0,first=0;
        return SUCCEEDED(d->GetRenderState(D3DRS_ZWRITEENABLE,&write)) && write==DWORD(!fade) &&
            SUCCEEDED(d->GetTextureStageState(0,D3DTSS_ALPHAOP,&op)) &&
            op==(fade?D3DTOP_MODULATE:D3DTOP_SELECTARG2) &&
            SUCCEEDED(d->GetTextureStageState(0,D3DTSS_ALPHAARG1,&first)) &&
            first==(fade?D3DTA_TEXTURE:D3DTA_DIFFUSE);
    };
    for(unsigned i=0;i<std::size(TreeAssets);++i) {
        id=i+1;
        CHECK(SUCCEEDED(original->SetPrivateData(TreeTag,&id,sizeof(id),0)));
        const bool leaf=TreeAssets[i].kind==VegetationKind::Foliage;
        d->SetRenderState(D3DRS_ALPHATESTENABLE,TRUE);
        d->SetRenderState(D3DRS_TEXTUREFACTOR,0xffffffff);
        trees.beginFade(0x112);CHECK(verifyFade(false));trees.end();
        d->SetRenderState(D3DRS_TEXTUREFACTOR,0xc0ffffff);
        trees.beginFade(0x112);CHECK(verifyFade(leaf));trees.end();CHECK(verifyFade(false));
        d->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
        for(bool replace:{false,true}) {
            if(replace)CHECK(trees.begin(settings,true));
            trees.beginFade(0x112);CHECK(verifyFade(leaf));
            trees.end();CHECK(verifyFade(false));
        }
    }
    trees.invalidate();
    const auto *leaf=std::find_if(std::begin(TreeAssets),std::end(TreeAssets),
        [](const TreeAsset &a){return a.kind==VegetationKind::Foliage;});
    CHECK(leaf!=std::end(TreeAssets));
    id=unsigned(leaf-TreeAssets)+1;
    CHECK(SUCCEEDED(original->SetPrivateData(TreeTag,&id,sizeof(id),0)));
    d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
    d->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
    d->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    d->SetTextureStageState(1,D3DTSS_ALPHAARG1,D3DTA_TFACTOR);
    d->SetTextureStageState(1,D3DTSS_ALPHAARG2,D3DTA_DIFFUSE);
    for(DWORD fvf:{0x112u,0x212u,0x142u,0x102u}) {
        d->SetFVF(fvf);
        trees.beginFade(fvf);
        CHECK(SUCCEEDED(d->GetTextureStageState(1,D3DTSS_ALPHAARG2,&alphaState)) && alphaState==D3DTA_CURRENT);
        CHECK(SUCCEEDED(d->GetRenderState(D3DRS_ZWRITEENABLE,&alphaState)) && !alphaState);
        trees.end();
        CHECK(SUCCEEDED(d->GetTextureStageState(1,D3DTSS_ALPHAARG2,&alphaState)) && alphaState==D3DTA_DIFFUSE);
        CHECK(SUCCEEDED(d->GetTextureStageState(1,D3DTSS_ALPHAOP,&alphaState)) && alphaState==D3DTOP_SELECTARG1);
    }
    d->SetFVF(0x112);
    if(argc>1){
        // Optional read-only integration check against explicitly supplied local artwork.
        HMODULE library=LoadLibraryExW(L"d3dx9_43.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);CHECK(library);
        using Load=HRESULT(WINAPI*)(IDirect3DDevice9*,LPCWSTR,UINT,UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,DWORD,DWORD,D3DCOLOR,void*,PALETTEENTRY*,IDirect3DTexture9**);
        auto load=reinterpret_cast<Load>(GetProcAddress(library,"D3DXCreateTextureFromFileExW"));CHECK(load);
        unsigned accepted=0;
        for(int i=1;i<argc;i++)for(D3DFORMAT format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8,D3DFMT_A1R5G5B5,D3DFMT_A4R4G4B4,D3DFMT_R5G6B5}){
            if(format!=D3DFMT_UNKNOWN&&format!=D3DFMT_A8R8G8B8&&
               !strstr(argv[i],"MaFlPrTr04")&&!strstr(argv[i],"maflprtr04"))continue;
            const int count=MultiByteToWideChar(CP_UTF8,0,argv[i],-1,nullptr,0);CHECK(count>0);
            std::wstring file(count,L'\0');MultiByteToWideChar(CP_UTF8,0,argv[i],-1,file.data(),count);
            Com<IDirect3DTexture9> source;
            CHECK(SUCCEEDED(load(d,file.c_str(),UINT(-1),UINT(-1),0,0,format,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,source.out())));
            d->SetTexture(0,source);CHECK(trees.begin(settings,true));d->GetTexture(0,restored.out());CHECK(restored.p!=source.p);
            trees.end();d->GetTexture(0,restored.out());CHECK(restored.p==source.p);accepted++;
        }
        FreeLibrary(library);trees.beginFrame(false);CHECK(!trees.bytes());
        printf("PASS: %u original tree uploads identified and replaced read-only, including cataloged 16-bit variants.\n",accepted);
    }
    puts("PASS: exact-source rejection, all embedded mip chains, shared cache, native texture/sampler restoration, off/master gates, invalidation and lazy recreation.");
    return 0;
}
