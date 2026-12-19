// Directional shadow maps for the main camera only. Only verified static
// placements survive a frame boundary, with the same write stamps as mirrors.
void SceneFX::resetShadows(bool release) {
    restoreNativeShadow();
    nativeShadowKept_ = shadowFrame_ = shadowFailed_ = shadowApplied_ = false;
    terrainDraws_ = terrainTriangles_ = actorGap_ = 0;
    classifiedWorld_=0;
    for (auto &map : shadows_) {
        map.commands.clear();
        map.draws = map.triangles = 0;
        map.ready = false;
        if (release) { map.target.clear(); map.depth.out(); map.phaseValid=false; }
    }
    if (!release) return;
    staticShadows_.reset();
    nativeShadowMap_.out();
    shadowFallback_ = false;
    clearShadowScenery();
    shadowOutput_.clear();
    shadowMask_.clear();
    previousMask_.clear();
    shadowHistory_ = {};
    shadowRigidVS_.out();
    shadowSkinVS_.out();
    shadowCastPS_.out();
    shadowVisibilityPS_.out();
    shadowContactPS_.out();
    shadowResolvePS_.out();
}

static bool NativeShadowTarget(const D3DSURFACE_DESC &info) {
    return (info.Usage & D3DUSAGE_RENDERTARGET) && info.Format==D3DFMT_R5G6B5 &&
           info.Width==info.Height && (info.Width==2048 || info.Width==1024 || info.Width==512);
}

void SceneFX::observeShadowTarget(IDirect3DSurface9 *target) {
    // Flyff draws the combined silhouette into a square RGB565 texture
    // without a depth surface. Keep its identity only until Present.
    D3DSURFACE_DESC info{};
    Com<IDirect3DSurface9> depth;
    if (FAILED(target->GetDesc(&info)) || !NativeShadowTarget(info) ||
        device_->GetDepthStencilSurface(depth.out())!=D3DERR_NOTFOUND) return;
    Com<IDirect3DTexture9> texture;
    if (SUCCEEDED(target->GetContainer(IID_IDirect3DTexture9,reinterpret_cast<void **>(texture.out()))))
        std::swap(nativeShadowMap_.p,texture.p);
}

// Flyff projects its combined character/prop map in stage 2, after the
// terrain blend mask. Leave ordinary lightmaps and the source RT untouched.
void SceneFX::muteNativeShadow(const Settings &s) {
    if (!camera_ || shadowFailed_ || nativeShadowOp_!=D3DTOP_DISABLE ||
        !s.shadowsActive() || s.shadowStrength <= 0) return;
    Com<IDirect3DBaseTexture9> layer;
    if (FAILED(device_->GetTexture(2,layer.out())) || !layer.p || layer->GetType()!=D3DRTYPE_TEXTURE) return;
    DWORD op=0,coord=0,flags=0,a=0,b=0;
    Com<IDirect3DPixelShader9> ps;
    if (nativeShadowMap_.p) {
        if (layer.p!=nativeShadowMap_.p) return;
    } else {
        // The clear can predate capture. Accept both the affine mapping and
        // DX9's homogeneous texture coordinates with a projected divisor.
        D3DSURFACE_DESC info{};
        if (FAILED(static_cast<IDirect3DTexture9 *>(layer.p)->GetLevelDesc(0,&info)) ||
            !NativeShadowTarget(info) ||
            FAILED(device_->GetTextureStageState(2,D3DTSS_TEXCOORDINDEX,&coord)) ||
            (coord & 0xffff0000)!=D3DTSS_TCI_CAMERASPACEPOSITION ||
            FAILED(device_->GetTextureStageState(2,D3DTSS_TEXTURETRANSFORMFLAGS,&flags))) return;
        const DWORD count=flags&7;
        if ((flags&~DWORD(D3DTTFF_PROJECTED|7)) || count<2 || count>4 ||
            ((flags&D3DTTFF_PROJECTED) && count<3)) return;
    }
    if (FAILED(device_->GetPixelShader(ps.out())) || ps.p ||
        FAILED(device_->GetTextureStageState(2,D3DTSS_COLOROP,&op)) ||
        (op!=D3DTOP_MODULATE && op!=D3DTOP_MODULATE2X && op!=D3DTOP_MODULATE4X) ||
        FAILED(device_->GetTextureStageState(2,D3DTSS_COLORARG1,&a)) ||
        FAILED(device_->GetTextureStageState(2,D3DTSS_COLORARG2,&b))) return;
    DWORD pass;
    if (a==D3DTA_CURRENT && b==D3DTA_TEXTURE) pass=D3DTOP_SELECTARG1;
    else if (a==D3DTA_TEXTURE && b==D3DTA_CURRENT) pass=D3DTOP_SELECTARG2;
    else return;
    // In actors-only mode the terrain receives the native map before
    // the first skinned draw can initialize the ShadowFX light.
    if (!shadowFrame_) setupShadows(s);
    if (!shadowFrame_) return;
    performance::EffectReads::invalidate();
    if (shadowFallback_ || FAILED(device_->SetTextureStageState(2,D3DTSS_COLOROP,pass)))
        nativeShadowKept_=true;
    else nativeShadowOp_=op;
}

void SceneFX::restoreNativeShadow() {
    if (nativeShadowOp_==D3DTOP_DISABLE) return;
    device_->SetTextureStageState(2,D3DTSS_COLOROP,nativeShadowOp_);
    nativeShadowOp_=D3DTOP_DISABLE;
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
        const float pitch = 2*radius/size;
        bool continuous = map.phaseValid && map.pitch==pitch;
        for (int k=0; k<3; ++k)
            continuous &= std::abs(eye_[k]-map.lastEye[k]) < radius;
        map.pitch = pitch;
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
            // Rotate the sampling grid about the local scene. Snapping the
            // absolute projection makes a one-second sun step sweep several
            // texels at Madrigal coordinates. Only eye travel advances the
            // fractional texel phase, preserving world lock during an orbit.
            auto &world = map.worldRows[a];
            double origin = 0, travel = 0;
            for (int k=0; k<3; ++k) {
                origin += double(axes[a][k])*eye_[k];
                travel += double(axes[a][k])*(double(eye_[k])-map.lastEye[k]);
                world[k] = double(axes[a][k])*scale;
            }
            double anchor = std::round(origin);
            if (a<2) {
                auto &phase = map.phase[a];
                phase = continuous ? std::remainder(phase+travel,double(pitch)) : 0.;
                const double focus = row[2]/scale * s.shadowDistance * .34f;
                anchor = origin-phase + std::round((focus+phase)/pitch)*pitch;
            }
            const double offset = a==2 ? .5 : (a ? -1. : 1.)/size;
            world[3] = offset-anchor*scale;
            row[3] = float(offset+(origin-anchor)*scale);
        }
        std::copy_n(eye_,3,map.lastEye);
        map.phaseValid = true;
    }
    staticShadows_.start(device_);
    shadowFrame_ = true;
}

void SceneFX::captureShadow(const Settings &s, SurfaceDraw draw, bool skinned, DWORD fvf) {
    const performance::EffectReads::Input inputState(device_);
    if (!camera_ || !s.shadowsActive() || shadowFailed_ || (!skinned && fvf==0x212 && !s.shadowWorld) ||
        !draw.primitives || (draw.type != D3DPT_TRIANGLELIST && draw.type != D3DPT_TRIANGLESTRIP) ||
        (!skinned && fvf != 0x112 && fvf != 0x212)) return;
    auto &map = shadows_[skinned ? 1 : 0];
    // Repeated terrain splat layers must never exhaust the prop budget.
    const bool terrain = !skinned && fvf == 0x212;
    auto &draws = terrain ? terrainDraws_ : map.draws;
    auto &triangles = terrain ? terrainTriangles_ : map.triangles;
    const UINT budget = terrain ? 320000 : skinned ? 420000 : 940000;
    if (draws >= (terrain ? MaxTerrainDraws : skinned ? 1536u : 4096u) || draw.primitives > budget-triangles) return;
    DWORD z = 0, write = 0, blend = 0, test = 0, ref = 0;
    inputState.GetRenderState(D3DRS_ZENABLE, &z);
    inputState.GetRenderState(D3DRS_ZWRITEENABLE, &write);
    inputState.GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    inputState.GetRenderState(D3DRS_ALPHATESTENABLE, &test);
    if (!z || !write || (blend && !test && !terrain)) return;
    D3DMATRIX view{}, projection{};
    D3DVIEWPORT9 vp{};
    UINT frequency = 0;
    Com<IDirect3DPixelShader9> ps;
    if (FAILED(inputState.GetPixelShader(ps.out())) || ps.p ||
        FAILED(inputState.GetStreamSourceFreq(0,&frequency)) || frequency != 1 ||
        FAILED(inputState.GetViewport(&vp)) || vp.X != viewport_.X || vp.Y != viewport_.Y ||
        vp.Width != viewport_.Width || vp.Height != viewport_.Height ||
        FAILED(inputState.GetTransform(D3DTS_VIEW,&view)) ||
        FAILED(inputState.GetTransform(D3DTS_PROJECTION,&projection))) return;
    for (int i=0; i<4; ++i)
        for (int j=0; j<4; ++j)
            if (std::abs(projection.m[i][j]-projection_.m[i][j])>.00001f ||
                (i<3 && j<3 && std::abs(view.m[i][j]-view_.m[i][j])>.00001f)) return;
    if (!shadowFrame_) setupShadows(s);
    if (!shadowFrame_) return;

    const bool animated = skinned && s.shadowActors;
    std::shared_ptr<ShadowCommand> cmd = animated
        ? command<SkinCommand>(staticShadows_.enabled)
        : command<ShadowCommand>(staticShadows_.enabled);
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
        // Unproject the model origin from the same constants as ShadowSkinVS.
        // Fixed-function WORLD may still belong to the previous model.
        const float x=(cmd->placement[0][3]-projection_._31*depth)/projection_._11;
        const float y=(cmd->placement[1][3]-projection_._32*depth)/projection_._22;
        for (int i=0;i<3;++i)
            actorOrigin_[i]=eye_[i]+x*view_.m[i][0]+y*view_.m[i][1]+depth*view_.m[i][2];
        actorGap_=8;
        if (s.shadowActors) {
            auto *skin = static_cast<SkinCommand *>(cmd.get());
            if (FAILED(device_->GetVertexShaderConstantF(0,skin->matrices,84))) return;
            cmd->pose = skin->matrices;
        }
    } else {
        if (FAILED(inputState.GetTransform(D3DTS_WORLD,&cmd->world))) return;
    }
    if (!terrain) {
        D3DSURFACE_DESC info{};
        if (FAILED(device_->GetTexture(0,cmd->art.out())) || !cmd->art.p ||
            cmd->art->GetType() != D3DRTYPE_TEXTURE ||
            FAILED(static_cast<IDirect3DTexture9 *>(cmd->art.p)->GetLevelDesc(0,&info)) ||
            (info.Usage & D3DUSAGE_RENDERTARGET)) return;
        if (test) inputState.GetRenderState(D3DRS_ALPHAREF,&ref);
        cmd->cut = std::clamp(ref/255.f,.08f,.95f);
    }
    cmd->terrain = terrain;
    cmd->draw = draw;
    if (terrain) {
        actorGap_=0;
        if (rememberShadowTerrain(cmd) || outsideShadowMap(*cmd)) return;
    }
    // Flyff interleaves rigid attachments with RenderSkin. Match only
    // adjacent indexed draws near the current model, in either draw order.
    auto attached=[&](const ShadowCommand &part) {
        const auto &m=part.world;
        const float x=m._41-actorOrigin_[0],y=m._42-actorOrigin_[1],z=m._43-actorOrigin_[2];
        return part.draw.indexed && part.stride==32 && !part.terrain &&
               y>=-.15f && y<3.25f && x*x+z*z<2.25f;
    };
    auto &actors=shadows_[1], &world=shadows_[0];
    auto addAttachment=[&](const std::shared_ptr<ShadowCommand> &part) {
        if (!s.shadowActors || actors.draws>=1536 || part->draw.primitives>420000-actors.triangles) return;
        actors.commands.push_back(part);
        ++actors.draws;
        actors.triangles+=part->draw.primitives;
    };
    if (skinned) {
        auto &q=world.commands;
        for (size_t i=q.size(),left=8; i && left; --left) {
            const auto &part=q[--i];
            if (!part->cacheable || !attached(*part)) break;
            addAttachment(part);
            world.triangles-=part->draw.primitives;
            --world.draws;
            q.pop_back();
        }
        if (!s.shadowActors || actors.draws>=1536 || draw.primitives>420000-actors.triangles) return;
    } else if (!terrain) {
        cmd->cacheable=!memcmp(&view,&view_,sizeof(view)) &&
                       (cmd->world._41 || cmd->world._42 || cmd->world._43);
        if (actorGap_ && cmd->cacheable && attached(*cmd)) {
            --actorGap_;
            addAttachment(cmd);
            return;
        }
        actorGap_=0;
        cmd->actorOnly=!s.shadowWorld;
    }
    if (map.commands.size() >= (skinned ? 0u : classifiedWorld_)+384) flushSurfaces(true);
    map.commands.push_back(std::move(cmd));
    ++draws;
    triangles += draw.primitives;
}

// Wait until the adjacent skin draws are known before admitting any
// placement to the static cache. Recovered commands are already classified.
void SceneFX::finishShadowGroup() {
    auto &world=shadows_[0];
    auto &queue=world.commands;
    if (classifiedWorld_>=queue.size()) return;
    queue.erase(std::remove_if(queue.begin()+classifiedWorld_,queue.end(),[&](const auto &part) {
        if (part->actorOnly) {
            --world.draws;
            world.triangles-=part->draw.primitives;
            return true;
        }
        if (part->cacheable) {
            rememberScenery(shadowScenery_,part,3072);
            part->cacheable=false;
        }
        return false;
    }),queue.end());
    classifiedWorld_=queue.size();
}

// Reuse existing CPU bounds for native 9x9 terrain patches. Reject only
// boxes wholly outside the light's XY projection, never the main camera's.
bool SceneFX::outsideShadowMap(const ShadowCommand &cmd) const {
    const auto &draw=cmd.draw;
    if (!draw.indexed || draw.vertices!=grass_bounds::Block ||
        cmd.stride!=grass_bounds::Stride || cmd.offset%cmd.stride) return false;
    static constexpr D3DMATRIX identity{{{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}}};
    if (memcmp(&cmd.world,&identity,sizeof(identity))) return false;
    const int64_t first=int64_t(draw.baseVertex)+draw.minVertex+cmd.offset/cmd.stride;
    if (first<0 || first%grass_bounds::Block) return false;
    Com<grass_bounds::Bounds> bounds;
    bounds.p=grass_bounds::get(cmd.vertices);
    const auto block=size_t(first/grass_bounds::Block);
    if (!bounds.p || bounds->stride!=cmd.stride || block>=bounds->boxes.size()) return false;
    const auto &box=bounds->boxes[block];
    if (!box.valid) return false;
    for (int i=0;i<2;++i) {
        const auto &axis=shadows_[0].worldRows[i];
        double low=axis[3], high=axis[3];
        for (int j=0;j<3;++j) {
            low+=axis[j]*(axis[j]<0 ? box.hi[j] : box.lo[j]);
            high+=axis[j]*(axis[j]<0 ? box.lo[j] : box.hi[j]);
        }
        if (low>1.01 || high< -1.01) return true;
    }
    return false;
}

// Return true only for a duplicate material layer in the current frame.
bool SceneFX::rememberShadowTerrain(const std::shared_ptr<ShadowCommand> &cmd) {
    const auto key=LandPatchKey(*cmd);
    auto it=shadowTerrain_.find(key);
    if (it!=shadowTerrain_.end()) {
        auto &old=it->second;
        if (old.vertices==SceneryStamp(cmd->vertices,false)) {
            // A 9x9 patch is submitted in separate index spans. Replace
            // the entire previous LOD, then deduplicate only exact repeats.
            if (old.frame!=sceneryFrame_) {
                old.parts.clear();
                old.frame=sceneryFrame_;
            }
            uint64_t stamp=0;
            for (const auto &part:old.parts) {
                if (part.mesh->indices.p!=cmd->indices.p) continue;
                if (part.indices!=SceneryStamp(cmd->indices,false)) continue;
                stamp=part.indices;
                const auto &a=part.mesh->draw, &b=cmd->draw;
                if (a.type==b.type && a.first==b.first && a.primitives==b.primitives &&
                    a.baseVertex==b.baseVertex && a.minVertex==b.minVertex && a.vertices==b.vertices)
                    return true;
            }
            if (old.parts.size()>=8) return false;
            if (cmd->indices.p && !stamp) {
                D3DINDEXBUFFER_DESC ib{};
                if (FAILED(cmd->indices->GetDesc(&ib)) || (ib.Usage&D3DUSAGE_DYNAMIC) ||
                    !(stamp=SceneryStamp(cmd->indices,true))) return false;
            }
            old.parts.push_back({cmd,stamp});
            return false;
        }
        shadowTerrain_.erase(it);
    }
    if (shadowTerrain_.size()>=4096) return false;
    D3DVERTEXBUFFER_DESC vb{};
    D3DINDEXBUFFER_DESC ib{};
    if (FAILED(cmd->vertices->GetDesc(&vb)) || (cmd->indices.p && FAILED(cmd->indices->GetDesc(&ib))) ||
        ((vb.Usage|ib.Usage)&D3DUSAGE_DYNAMIC)) return false;
    auto vertex=SceneryStamp(cmd->vertices,true),index=SceneryStamp(cmd->indices,true);
    if (vertex && (!cmd->indices.p || index))
        shadowTerrain_.emplace(key,ShadowPatch{{{cmd,index}},sceneryFrame_,vertex});
    return false;
}

void SceneFX::recoverShadowCasters() {
    auto &map = shadows_[0];
    // The light frustum can still see the far side of the valley after
    // the main camera stops submitting it. Keep the terrain budget separate.
    for (auto it=shadowTerrain_.begin(); it!=shadowTerrain_.end();) {
        auto &item=it->second;
        if (item.frame==sceneryFrame_) { ++it; continue; }
        if (item.parts.empty() || item.vertices!=SceneryStamp(item.parts.front().mesh->vertices,false) ||
            std::any_of(item.parts.begin(),item.parts.end(),[](const auto &part) {
                return part.indices!=SceneryStamp(part.mesh->indices,false);
            })) {
            it=shadowTerrain_.erase(it);
            continue;
        }
        ++it;
        for (const auto &span:item.parts) {
            const auto &part=span.mesh;
            if (outsideShadowMap(*part)) continue;
            const auto n=part->draw.primitives;
            if (terrainDraws_>=MaxTerrainDraws || n>320000-terrainTriangles_) break;
            map.commands.push_back(part);
            ++terrainDraws_;
            terrainTriangles_+=n;
        }
    }
    for (auto it=shadowScenery_.begin(); it!=shadowScenery_.end();) {
        auto &item = it->second;
        if (item.frame == sceneryFrame_) { ++it; continue; }
        if (!reusable(item)) {
            it=shadowScenery_.erase(it);
            continue;
        }
        ++it;
        const auto n = item.mesh->draw.primitives;
        if (map.draws>=4096 || n>940000-map.triangles) continue;
        map.commands.push_back(item.mesh);
        ++map.draws;
        map.triangles+=n;
    }
}

bool SceneFX::replayShadows(ShadowMap &map, bool actor, bool complete) {
    if (map.commands.empty()) return true;
    using Match=performance::StaticShadows::Match;
    const auto match=actor ? Match::Bypass : staticShadows_.check(map,complete,SceneryStamp);
    auto &stats=performance::effectStats;
    if (match==Match::Reuse) {map.ready=true;++stats.reused;return true;}
    if (actor) stats.animated+=DWORD(map.commands.size());
    else {
        stats.rigid+=DWORD(map.commands.size());
        ++stats.worldPass;
        if(!complete || map.ready)++stats.partial;
        else if(match==Match::Bypass)++stats.ineligible;
    }
    auto *d = device_;
    const UINT size = map.size;
    if ((!map.depth.p && FAILED(d->CreateDepthStencilSurface(size,size,D3DFMT_D24X8,
            D3DMULTISAMPLE_NONE,0,FALSE,map.depth.out(),nullptr))) ||
        (!shadowCastPS_.p && FAILED(d->CreatePixelShader(ShaderShadowCastPS,shadowCastPS_.out()))) ||
        !map.target.make(d,map.size,map.size,D3DFMT_R32F)) return false;
    if (actor && !shadowRigidVS_.p &&
        FAILED(d->CreateVertexShader(ShaderShadowRigidVS,shadowRigidVS_.out()))) return false;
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
    d->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR);
    // Foliage cutouts use the light's footprint, independent of the last
    // main-camera material or the draw that triggered a resource barrier.
    d->SetSamplerState(0,D3DSAMP_MAXMIPLEVEL,0);
    d->SetSamplerState(0,D3DSAMP_MIPMAPLODBIAS,0);
    d->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,FALSE);
    d->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
    d->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
    if (!map.ready && FAILED(d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xffffffff,1,0)))
        return false;
    const float lens[] = {projection_._11,projection_._22,projection_._31,projection_._32};
    d->SetVertexShaderConstantF(88,lens,1);
    if (actor) d->SetVertexShaderConstantF(89,map.rows[0],3);
    if (!actor && FAILED(d->SetFVF(0x112))) return false;
    performance::EffectReplay bindings(d);
    performance::ShadowBounds bounds;
    bool skinActive=actor;
    for (const auto &cmd : map.commands) {
        const bool skin=bool(cmd->pose);
        if (skinActive!=skin) {
            if (FAILED(d->SetVertexShader(skin ? shadowSkinVS_.p : shadowRigidVS_.p)) ||
                (!skin && FAILED(bindings.SetFVF(0x112)))) return false;
            skinActive=skin;
        }
        const auto &draw = cmd->draw;
        const float material[] = {cmd->cut,cmd->terrain ? -1.f : 1.f,0,0};
        if (skin && !bindings.skin(cmd->declaration,cmd->pose)) return false;
        // Avoid a view-space round trip for rigid casters. With kilometer-scale
        // map coordinates even tiny camera rotations used to move cutout edges.
        if (!skin) {
            for (int i=0; i<3; ++i)
                for (int j=0; j<4; ++j) {
                    double v = 0;
                    for (int k=0; k<4; ++k) v += cmd->world.m[j][k]*map.worldRows[i][k];
                    cmd->placement[i][j] = float(v);
                }
            // Keep the command in the ordered history and in the caster
            // budget. Only avoid GPU submission for this light projection.
            if (staticShadows_.enabled && !cmd->terrain && bounds.reject(*cmd)) {
                if (actor) --stats.animated;
                else --stats.rigid;
                continue;
            }
        }
        if (FAILED(bindings.SetVertexShaderConstantF(84,cmd->placement[0],skin ? 4 : 3)) ||
            FAILED(bindings.SetPixelShaderConstantF(0,material,1)) || FAILED(bindings.SetTexture(0,cmd->art)) ||
            FAILED(bindings.SetStreamSource(0,cmd->vertices,cmd->offset,cmd->stride))) return false;
        if (draw.indexed) {
            if (FAILED(bindings.SetIndices(cmd->indices)) ||
                FAILED(d->DrawIndexedPrimitive(draw.type,draw.baseVertex,draw.minVertex,draw.vertices,
                                               draw.first,draw.primitives))) return false;
        } else if (FAILED(d->DrawPrimitive(draw.type,draw.first,draw.primitives))) return false;
    }
    map.ready = true;
    if (match==Match::Rebuild) staticShadows_.rendered();
    return true;
}

IDirect3DTexture9 *SceneFX::shadeWorld(IDirect3DTexture9 *input, const Settings &s, IDirect3DTexture9 *mist) {
    auto &world = shadows_[0];
    auto &actors = shadows_[1];
    if (!s.shadowsActive() || shadowFailed_ || !shadowFrame_ || (!fastFrame_ && !world.ready && !actors.ready)) return input;
    const UINT w = output_.width, h = output_.height, scale = s.shadowDetailed ? 1 : 2;
    // Keep only visibility at a stationary viewpoint. Reusing the last
    // completed mask costs one extra target, without an extra draw or copy.
    const auto now = GetTickCount64();
    auto &prev = shadowHistory_;
    const bool record = world.ready && skyMinutes_>=0 && !nativeShadowKept_ &&
                        s.shadowStrength>0 && !(s.timeOverride && s.freezeTime);
    const UINT mw=(w+scale-1)/scale, mh=(h+scale-1)/scale;
    float history = 0;
    if (record && prev.minute>=0 && prev.frame+1==sceneryFrame_ && now-prev.tick<120 &&
        prev.pitch==world.pitch && prev.softness==s.shadowSoftness && prev.length==s.shadowWorldLength &&
        std::abs(skyMinutes_-prev.minute)<.15f &&
        (sky_cycle::sun(prev.minute).y>0)==(sky_cycle::sun(skyMinutes_).y>0) &&
        !memcmp(&view_,&prev.view,sizeof(view_)) && !memcmp(&projection_,&prev.projection,sizeof(projection_)) &&
        !memcmp(&viewport_,&prev.viewport,sizeof(viewport_)) &&
        shadowMask_.width==mw && shadowMask_.height==mh &&
        previousMask_.make(device_,mw,mh,D3DFMT_A16B16G16R16F)) {
        previousMask_.swap(shadowMask_);
        history = std::min(.92f,std::exp(-float(now-prev.tick)/145.f));
    }
    prev.minute=-1;
    auto &visibility = fastFrame_ ? shadowContactPS_ : shadowVisibilityPS_;
    if (!shadowMask_.make(device_,mw,mh,D3DFMT_A16B16G16R16F) ||
        !shadowOutput_.make(device_,w,h) ||
        (!visibility.p && FAILED(device_->CreatePixelShader(fastFrame_ ? ShaderShadowContactPS : ShaderShadowVisibilityPS, visibility.out()))) ||
        (!shadowResolvePS_.p && FAILED(device_->CreatePixelShader(ShaderShadowResolvePS,shadowResolvePS_.out())))) return input;
    const float vx = float(viewport_.Width), vy = float(viewport_.Height);
    const float parameters[][4] = {
        {projection_._11,projection_._22,projection_._33,projection_._43},
        {2.f*w/(vx*projection_._11),-2.f*h/(vy*projection_._22),
         (-1-(2*viewport_.X+1)/vx-projection_._31)/projection_._11,
         (1+(2*viewport_.Y+1)/vy-projection_._32)/projection_._22},
        {world.pitch,actors.pitch,.12f+.17f*s.shadowSoftness,s.shadowDistance},
        // The recovery frame may already contain the native projection.
        // Keep lighting and verify the pass without darkening it twice.
        {nativeShadowKept_ ? 0.f : s.shadowStrength,s.shadowSoftness,s.shadowLighting,shadowWarmth_},
        {shadowNight_,depth_.quantum()/std::max(.000001f,std::abs(projection_._43)),world.ready ? 1.f : 0.f,actors.ready ? 1.f : 0.f},
        {1.f/w,1.f/h,1.f/shadowMask_.width,1.f/shadowMask_.height},
        {view_._21,view_._22,view_._23,s.shadowLighting>0 ? s.shadowLightDistance : 0.f},
        {history,.5f*world.size*world.pitch,.5f*actors.size*actors.pitch,fastFrame_ ? 1.f : 0.f},
        {mist ? 1.f : 0.f,0,0,0}
    };
    device_->SetPixelShaderConstantF(90,world.rows[0],3);
    device_->SetPixelShaderConstantF(93,actors.rows[0],3);
    device_->SetPixelShaderConstantF(96,parameters[0],std::size(parameters));
    PointSampler point(device_,0);
    if (!pass(shadowMask_,visibility,world.ready ? world.target.texture.p : nullptr,
              depth_.texture(),actors.ready ? actors.target.texture.p : nullptr)) return input;
    if (mist) device_->SetTexture(7,mist);
    const bool resolved=pass(shadowOutput_,shadowResolvePS_,input,depth_.texture(),shadowMask_.texture);
    if (mist) device_->SetTexture(7,nullptr);
    if (!resolved) return input;
    if (record)
        prev = {view_,projection_,viewport_,sceneryFrame_,skyMinutes_,world.pitch,s.shadowSoftness,s.shadowWorldLength,now};
    shadowApplied_ = true;
    return shadowOutput_.texture;
}
