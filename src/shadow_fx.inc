// Directional shadow maps for the main camera only. Meshes are borrowed until
// the same write barrier used by surface reflections, never across frames.
void SceneFX::resetShadows(bool release) {
    shadowFrame_ = shadowFailed_ = false;
    for (auto &map : shadows_) {
        map.commands.clear();
        map.draws = map.triangles = 0;
        map.ready = false;
        if (release) { map.target.clear(); map.depth.out(); }
    }
    if (!release) return;
    shadowOutput_.clear();
    shadowMask_.clear();
    shadowRigidVS_.out();
    shadowSkinVS_.out();
    shadowCastPS_.out();
    shadowVisibilityPS_.out();
    shadowResolvePS_.out();
}

void SceneFX::setupShadows(const Settings &s) {
    // Use the world clock independently of the sky replacement. Standalone
    // DX9 hosts without a clock can still supply a directional light.
    float minute = skyMinutes_;
    if (minute < 0 && s.timeOverride) minute = s.timeMinutes;
    float x = 0, y = 0, z = 0;
    shadowNight_ = shadowWarmth_ = 0;
    if (minute >= 0 && minute <= 1440) {
        const auto sun = sky_cycle::sun(minute);
        const auto moon = sky_cycle::moon(minute);
        const bool night = sun.y <= 0;
        x = night ? moon.x : sun.x;
        y = night ? moon.y : sun.y;
        z = night ? moon.z : sun.z;
        shadowNight_ = std::clamp(.5f - 6.f * sun.y, 0.f, 1.f);
        shadowWarmth_ = sky_cycle::sample(minute, 1).rows[2][3];
    } else if (sunValid_) {
        x = -sun_.Direction.x;
        y = -sun_.Direction.y;
        z = -sun_.Direction.z;
        shadowNight_ = 1 - Daylight(sun_.Diffuse);
    } else return;
    const float h = std::sqrt(x*x + z*z);
    if (!std::isfinite(h) || !std::isfinite(y)) return;
    const float azX = h > .0001f ? x/h : 1, azZ = h > .0001f ? z/h : 0;
    const float elevation = std::clamp(2*y, 0.f, 1.f);
    const float worldLength = std::min(3.8f, h/std::max(.14f,y)) * s.shadowWorldLength;
    const float actorLength = (1.03f + 1.16f*(1-elevation)) * s.shadowActorLength;
    for (int i=0; i<2; ++i) {
        auto &map = shadows_[i];
        const float radius = s.shadowDistance * (i ? .49f : .71f);
        const UINT size = i ? (s.shadowDetailed ? 1536 : 1024) : (s.shadowDetailed ? 2048 : 1536);
        if (size != map.size) map.depth.out();
        map.size = size;
        map.pitch = 2*radius/size;
        const float length = i ? actorLength : worldLength;
        const float vertical = 1/std::sqrt(1 + length*length), horizontal = length*vertical;
        const float axes[3][3] = {{azZ,0,-azX}, {-azX*vertical,horizontal,-azZ*vertical},
                                  {azX*horizontal,vertical,azZ*horizontal}};
        for (int a=0; a<3; ++a) {
            float *row = map.rows[a];
            const float scale = a==2 ? -1.f/512 : 1/radius;
            for (int k=0; k<3; ++k)
                row[k] = (axes[a][0]*view_.m[0][k] + axes[a][1]*view_.m[1][k] +
                          axes[a][2]*view_.m[2][k])*scale;
            // Snap the light-space origin, not individual moving casters.
            const float origin = axes[a][0]*eye_[0] + axes[a][1]*eye_[1] + axes[a][2]*eye_[2];
            const float focus = origin + row[2]/scale * s.shadowDistance * .34f;
            row[3] = a==2 ? .5f : (origin-std::round(focus/map.pitch)*map.pitch)*scale + (a ? -1.f : 1.f)/size;
        }
    }
    shadowFrame_ = true;
}

void SceneFX::captureShadow(const Settings &s, SurfaceDraw draw, bool skinned, DWORD fvf) {
    if (!camera_ || !s.shadowsActive() || shadowFailed_ || !(skinned ? s.shadowActors : s.shadowWorld) ||
        !draw.primitives || (draw.type != D3DPT_TRIANGLELIST && draw.type != D3DPT_TRIANGLESTRIP) ||
        (!skinned && fvf != 0x112 && fvf != 0x212)) return;
    auto &map = shadows_[skinned ? 1 : 0];
    const UINT budget = skinned ? 420000 : 940000;
    if (map.draws >= (skinned ? 1536u : 4096u) || draw.primitives > budget-map.triangles) return;
    const bool terrain = !skinned && fvf == 0x212;
    DWORD z = 0, write = 0, blend = 0, test = 0, ref = 0;
    device_->GetRenderState(D3DRS_ZENABLE, &z);
    device_->GetRenderState(D3DRS_ZWRITEENABLE, &write);
    device_->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    device_->GetRenderState(D3DRS_ALPHATESTENABLE, &test);
    if (!z || !write || (blend && !test && !terrain)) return;
    D3DMATRIX view{}, projection{};
    D3DVIEWPORT9 vp{};
    UINT frequency = 0;
    Com<IDirect3DPixelShader9> ps;
    if (FAILED(device_->GetPixelShader(ps.out())) || ps.p ||
        FAILED(device_->GetStreamSourceFreq(0,&frequency)) || frequency != 1 ||
        FAILED(device_->GetViewport(&vp)) || vp.X != viewport_.X || vp.Y != viewport_.Y ||
        vp.Width != viewport_.Width || vp.Height != viewport_.Height ||
        FAILED(device_->GetTransform(D3DTS_VIEW,&view)) ||
        FAILED(device_->GetTransform(D3DTS_PROJECTION,&projection))) return;
    for (int i=0; i<4; ++i)
        for (int j=0; j<4; ++j)
            if (std::abs(projection.m[i][j]-projection_.m[i][j])>.00001f ||
                (i<3 && j<3 && std::abs(view.m[i][j]-view_.m[i][j])>.00001f)) return;
    if (!shadowFrame_) setupShadows(s);
    if (!shadowFrame_) return;

    auto cmd = std::make_unique<ShadowCommand>();
    if (FAILED(device_->GetStreamSource(0,cmd->vertices.out(),&cmd->offset,&cmd->stride)) ||
        !cmd->vertices.p || cmd->stride < 32 ||
        (draw.indexed && (FAILED(device_->GetIndices(cmd->indices.out())) || !cmd->indices.p))) return;
    if (skinned) {
        // Flyff RenderSkin uses two weights, two palette offsets and 28 3x4 bones.
        // Never reinterpret another program's stream as a skinned character.
        const D3DVERTEXELEMENT9 layout[] = {
            {0,0,D3DDECLTYPE_FLOAT3,0,D3DDECLUSAGE_POSITION,0},
            {0,12,D3DDECLTYPE_FLOAT2,0,D3DDECLUSAGE_BLENDWEIGHT,0},
            {0,20,D3DDECLTYPE_SHORT2,0,D3DDECLUSAGE_BLENDINDICES,0},
            {0,24,D3DDECLTYPE_FLOAT3,0,D3DDECLUSAGE_NORMAL,0},
            {0,36,D3DDECLTYPE_FLOAT2,0,D3DDECLUSAGE_TEXCOORD,0}, D3DDECL_END()};
        D3DVERTEXELEMENT9 elements[MAXD3DDECLLENGTH+1]{};
        UINT count = std::size(elements);
        if (cmd->stride != 44 || !draw.indexed ||
            FAILED(device_->GetVertexDeclaration(cmd->declaration.out())) || !cmd->declaration.p ||
            FAILED(cmd->declaration->GetDeclaration(elements,&count)) || count != std::size(layout) ||
            memcmp(elements,layout,sizeof(layout)) ||
            FAILED(device_->GetVertexShaderConstantF(84,cmd->placement[0],4))) return;
        const float depth = cmd->placement[3][3];
        if (!std::isfinite(depth) || depth < -8 || depth > s.shadowDistance+8) return;
        cmd->pose = std::make_unique<float[]>(84*4);
        if (FAILED(device_->GetVertexShaderConstantF(0,cmd->pose.get(),84))) return;
    } else {
        D3DMATRIX world{};
        if (FAILED(device_->GetTransform(D3DTS_WORLD,&world))) return;
        for (int i=0; i<3; ++i)
            for (int j=0; j<4; ++j)
                for (int k=0; k<4; ++k)
                    cmd->placement[i][j] += world.m[j][k]*view.m[k][i];
    }
    if (!terrain) {
        D3DSURFACE_DESC info{};
        if (FAILED(device_->GetTexture(0,cmd->art.out())) || !cmd->art.p ||
            cmd->art->GetType() != D3DRTYPE_TEXTURE ||
            FAILED(static_cast<IDirect3DTexture9 *>(cmd->art.p)->GetLevelDesc(0,&info)) ||
            (info.Usage & D3DUSAGE_RENDERTARGET)) return;
        if (test) device_->GetRenderState(D3DRS_ALPHAREF,&ref);
        cmd->cut = std::clamp(ref/255.f,.08f,.95f);
    }
    cmd->terrain = terrain;
    cmd->draw = draw;
    if (map.commands.size() >= 384) flushSurfaces(true);
    map.commands.push_back(std::move(cmd));
    ++map.draws;
    map.triangles += draw.primitives;
}

bool SceneFX::replayShadows(ShadowMap &map, bool actor) {
    if (map.commands.empty()) return true;
    auto *d = device_;
    const UINT size = map.size;
    if ((!map.depth.p && FAILED(d->CreateDepthStencilSurface(size,size,D3DFMT_D24X8,
            D3DMULTISAMPLE_NONE,0,FALSE,map.depth.out(),nullptr))) ||
        (!shadowCastPS_.p && FAILED(d->CreatePixelShader(ShaderShadowCastPS,shadowCastPS_.out()))) ||
        !map.target.make(d,map.size,map.size,D3DFMT_R32F)) return false;
    auto &vs = actor ? shadowSkinVS_ : shadowRigidVS_;
    if (!vs.p && FAILED(d->CreateVertexShader(actor ? ShaderShadowSkinVS : ShaderShadowRigidVS,vs.out())))
        return false;
    D3DVIEWPORT9 vp{0,0,map.size,map.size,0,1};
    // Each map keeps both color and depth across intervening resource barriers.
    if (FAILED(d->SetDepthStencilSurface(nullptr)) || FAILED(d->SetRenderTarget(0,map.target.surface)) ||
        FAILED(d->SetViewport(&vp)) || FAILED(d->SetDepthStencilSurface(map.depth)) ||
        FAILED(d->SetVertexShader(vs)) || FAILED(d->SetPixelShader(shadowCastPS_))) return false;
    for (auto key : {D3DRS_ALPHABLENDENABLE,D3DRS_SEPARATEALPHABLENDENABLE,D3DRS_ALPHATESTENABLE,
                     D3DRS_FOGENABLE,D3DRS_STENCILENABLE,D3DRS_SCISSORTESTENABLE,D3DRS_SRGBWRITEENABLE,
                     D3DRS_CLIPPLANEENABLE,D3DRS_DEPTHBIAS,D3DRS_SLOPESCALEDEPTHBIAS,D3DRS_WRAP0})
        d->SetRenderState(key,0);
    d->SetRenderState(D3DRS_ZENABLE,TRUE);
    d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
    d->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
    d->SetRenderState(D3DRS_CLIPPING,TRUE);
    d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    d->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID);
    d->SetRenderState(D3DRS_COLORWRITEENABLE,15);
    d->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
    d->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    d->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
    d->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
    d->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
    if (!map.ready && FAILED(d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xffffffff,1,0)))
        return false;
    const float lens[] = {projection_._11,projection_._22,projection_._31,projection_._32};
    d->SetVertexShaderConstantF(88,lens,1);
    d->SetVertexShaderConstantF(89,map.rows[0],3);
    if (!actor && FAILED(d->SetFVF(0x112))) return false;
    for (const auto &cmd : map.commands) {
        const auto &draw = cmd->draw;
        const float material[] = {cmd->cut,cmd->terrain ? -1.f : 1.f,0,0};
        if (actor && (FAILED(d->SetVertexDeclaration(cmd->declaration)) ||
                      FAILED(d->SetVertexShaderConstantF(0,cmd->pose.get(),84)))) return false;
        if (FAILED(d->SetVertexShaderConstantF(84,cmd->placement[0],4)) ||
            FAILED(d->SetPixelShaderConstantF(0,material,1)) || FAILED(d->SetTexture(0,cmd->art)) ||
            FAILED(d->SetStreamSource(0,cmd->vertices,cmd->offset,cmd->stride))) return false;
        if (draw.indexed) {
            if (FAILED(d->SetIndices(cmd->indices)) ||
                FAILED(d->DrawIndexedPrimitive(draw.type,draw.baseVertex,draw.minVertex,draw.vertices,
                                               draw.first,draw.primitives))) return false;
        } else if (FAILED(d->DrawPrimitive(draw.type,draw.first,draw.primitives))) return false;
    }
    map.ready = true;
    return true;
}

IDirect3DTexture9 *SceneFX::shadeWorld(IDirect3DTexture9 *input, const Settings &s) {
    auto &world = shadows_[0];
    auto &actors = shadows_[1];
    if (!s.shadowsActive() || shadowFailed_ || !shadowFrame_ || (!world.ready && !actors.ready)) return input;
    const UINT w = output_.width, h = output_.height, scale = s.shadowDetailed ? 1 : 2;
    if (!shadowMask_.make(device_,(w+scale-1)/scale,(h+scale-1)/scale,D3DFMT_A16B16G16R16F) ||
        !shadowOutput_.make(device_,w,h) ||
        (!shadowVisibilityPS_.p && FAILED(device_->CreatePixelShader(ShaderShadowVisibilityPS,shadowVisibilityPS_.out()))) ||
        (!shadowResolvePS_.p && FAILED(device_->CreatePixelShader(ShaderShadowResolvePS,shadowResolvePS_.out())))) return input;
    const float vx = float(viewport_.Width), vy = float(viewport_.Height);
    const float parameters[][4] = {
        {projection_._11,projection_._22,projection_._33,projection_._43},
        {2.f*w/(vx*projection_._11),-2.f*h/(vy*projection_._22),
         (-1-(2*viewport_.X+1)/vx-projection_._31)/projection_._11,
         (1+(2*viewport_.Y+1)/vy-projection_._32)/projection_._22},
        {world.pitch,actors.pitch,.12f+.17f*s.shadowSoftness,s.shadowDistance},
        {s.shadowStrength,s.shadowSoftness,s.shadowLighting,shadowWarmth_},
        {shadowNight_,0,world.ready ? 1.f : 0.f,actors.ready ? 1.f : 0.f},
        {1.f/w,1.f/h,1.f/shadowMask_.width,1.f/shadowMask_.height},
        {view_._21,view_._22,view_._23,0}
    };
    device_->SetPixelShaderConstantF(90,world.rows[0],3);
    device_->SetPixelShaderConstantF(93,actors.rows[0],3);
    device_->SetPixelShaderConstantF(96,parameters[0],std::size(parameters));
    PointSampler point(device_,0);
    if (!pass(shadowMask_,shadowVisibilityPS_,world.ready ? world.target.texture.p : nullptr,
              depth_.texture(),actors.ready ? actors.target.texture.p : nullptr) ||
        !pass(shadowOutput_,shadowResolvePS_,input,depth_.texture(),shadowMask_.texture)) return input;
    return shadowOutput_.texture;
}
