// This pass runs inside the existing world state guard, before grading and HUD draws.
bool SceneFX::replaceWeather(const Settings &s, Settings::Weather mode, float intensity) {
    if (!camera_ || !worldDepth_.p || !s.replaces(mode) || !(intensity > 0))
        return false;
    weatherSeen_ = true;
    if (!weatherReady_ || (mode == Settings::Weather::Sand && !prepareCirrus()))
        return false;
    weatherLevels_[int(mode)] = std::min(intensity, 1.f);
    return true;
}

bool SceneFX::weatherPrograms() {
    if ((!weatherVS_.p && FAILED(device_->CreateVertexShader(ShaderWeatherVS, weatherVS_.out()))) ||
        (!weatherPS_.p && FAILED(device_->CreatePixelShader(ShaderWeatherPS, weatherPS_.out()))) ||
        (!weatherAirPS_.p && FAILED(device_->CreatePixelShader(ShaderWeatherAirPS, weatherAirPS_.out()))) ||
        (!weatherDustPS_.p && FAILED(device_->CreatePixelShader(ShaderWeatherDustPS, weatherDustPS_.out()))))
        return false;
    if (weatherSeeds_.p) return true;
    Com<IDirect3DVertexBuffer9> buffer;
    constexpr DWORD fvf = D3DFVF_XYZ | D3DFVF_TEX1;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    if (FAILED(device_->GetCreationParameters(&creation))) return false;
    DWORD usage = D3DUSAGE_WRITEONLY;
    if (creation.BehaviorFlags & (D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MIXED_VERTEXPROCESSING))
        usage |= D3DUSAGE_SOFTWAREPROCESSING;
    if (FAILED(device_->CreateVertexBuffer(WeatherBufferBytes, usage, fvf,
                                            D3DPOOL_DEFAULT, buffer.out(), nullptr))) return false;
    void *data = nullptr;
    if (FAILED(buffer->Lock(0, 0, &data, 0))) return false;
    auto *out = static_cast<WeatherSeed *>(data);
    // The shader animates this immutable distribution in world space.
    UINT state = 0x7b91u;
    auto random = [&] {
        state = state * 1664525u + 1013904223u;
        return float(state >> 8) / 16777216.f;
    };
    constexpr float corners[][2] = {{-1,-1},{1,-1},{-1,1},{-1,1},{1,-1},{1,1}};
    for (UINT i = 0; i < WeatherCount; ++i) {
        const float x = random(), y = random(), z = random();
        for (auto &corner : corners)
            *out++ = {x, y, z, corner[0], corner[1]};
    }
    if (FAILED(buffer->Unlock())) return false;
    std::swap(buffer.p, weatherSeeds_.p);
    return true;
}

IDirect3DTexture9 *SceneFX::drawWeather(IDirect3DTexture9 *scene, IDirect3DTexture9 *spare, const Settings &s) {
    float sun[] = {-sun_.Direction.x, -sun_.Direction.y, -sun_.Direction.z};
    applySkySun(sun);
    const float ambient = std::max(.15f, .2126f*illumination_[0]+.7152f*illumination_[1]+.0722f*illumination_[2]);
    unsigned lamps = localLights(s) ? std::min(4u, bulbCount_) : 0;
    float params[7][4] = {
        {weatherSeconds_, 0, 0, float(lamps)},
        {ambient, lampWeight_*s.localStrength, s.puddles ? .38f*s.puddleRipples : .8f,
         s.puddles || s.surfaceReflections ? 1.f : 0.f},
        {sun[0], sun[1], sun[2], sunValid_ ? Daylight(sun_.Diffuse) : 0.f}};
    for (unsigned i = 0; i < lamps; ++i) std::copy_n(postBulbs_[i], 4, params[i+3]);

    for (auto mode : {Settings::Weather::Sand, Settings::Weather::Rain, Settings::Weather::Snow}) {
        float amount = weatherLevels_[int(mode)];
        if (!amount || !s.replaces(mode)) continue;
        const bool dust = mode == Settings::Weather::Sand;
        params[0][1] = float(int(mode));
        params[0][2] = amount;
        Target target;
        target.width = output_.width;
        target.height = output_.height;
        if (FAILED(spare->GetSurfaceLevel(0, target.surface.out())) ||
            FAILED(device_->SetVertexShaderConstantF(84, params[0], 7)) ||
            FAILED(device_->SetPixelShaderConstantF(84, params[0], 7))) {
            weatherReady_ = false;
            break;
        }
        if (dust) {
            device_->SetSamplerState(3, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
            device_->SetSamplerState(3, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
            device_->SetSamplerState(3, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            device_->SetSamplerState(3, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        }
        bool air = pass(target, dust ? weatherDustPS_.p : weatherAirPS_.p, scene, depth_.texture());
        if (dust) {
            device_->SetSamplerState(3, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            device_->SetSamplerState(3, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        }
        if (!air) {
            weatherReady_ = false;
            break;
        }
        device_->SetTexture(0, nullptr);
        device_->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device_->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        device_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device_->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        device_->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
        device_->SetRenderState(D3DRS_CLIPPING, TRUE);
        const UINT budget = dust ? 3072 : mode == Settings::Weather::Snow ? 7680 : WeatherCount;
        UINT count = std::max(1u, UINT(amount * budget * (s.sceneQuality && !fastFrame_ ? 1.f : .66f)));
        weatherReady_ = SUCCEEDED(device_->SetViewport(&viewport_)) &&
            SUCCEEDED(device_->SetStreamSourceFreq(0, 1)) &&
            SUCCEEDED(device_->SetStreamSource(0, weatherSeeds_, 0, sizeof(WeatherSeed))) &&
            SUCCEEDED(device_->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1)) &&
            SUCCEEDED(device_->SetVertexShader(weatherVS_)) &&
            SUCCEEDED(device_->SetPixelShader(weatherPS_)) &&
            SUCCEEDED(device_->DrawPrimitive(D3DPT_TRIANGLELIST, 0, count*2));
        device_->SetStreamSource(0, nullptr, 0, 0);
        device_->SetVertexShader(nullptr);
        device_->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        device_->SetRenderState(D3DRS_CLIPPING, FALSE);
        device_->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
        device_->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        D3DVIEWPORT9 full{0, 0, target.width, target.height, 0, 1};
        device_->SetViewport(&full);
        if (!weatherReady_) break;
        std::swap(scene, spare);
    }
    return scene;
}
