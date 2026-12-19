#include "settings.hpp"
#include <cstdio>
#include <cstring>
#include <limits>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            printf("FAIL %d: %s\n", __LINE__, #x);                                                           \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
int main() {
    {
        const wchar_t *path = L"build/v20-settings.ini";
        constexpr char original[] = "; personal notes\r\n[General]\r\nlanguage=ru\r\n"
            "[WaterFX]\r\nwater=0\r\n[SceneFX]\r\nao_strength=1.5\r\nshadow_strength=1.2\r\n"
            "[Custom]\r\nkeep_this=1";
        FILE *legacy = _wfopen(path, L"wb");
        CHECK(legacy && fputs(original, legacy) >= 0 && fclose(legacy) == 0);
        CHECK(Settings::upgradeConfig(path));
        Settings upgraded, shipped;
        CHECK(upgraded.load(path) && shipped.load(L"config/FENB.ini"));
        CHECK(upgraded.language == Language::Russian && !upgraded.water && upgraded.aoStrength == 1.5f);
        CHECK(upgraded.waterV2 == shipped.waterV2 && upgraded.aoGrassStrength == shipped.aoGrassStrength);
        CHECK(upgraded.shadowFX == shipped.shadowFX && upgraded.shadowLightDistance == shipped.shadowLightDistance);
        CHECK(upgraded.shadowStrength == 1.2f);
        CHECK(!upgraded.weatherFX && upgraded.weatherRain && upgraded.weatherSnow && upgraded.weatherSand);
        auto readIni = [path] {
            char bytes[2048]{};
            FILE *file = _wfopen(path, L"rb");
            if (!file) return std::string{};
            const auto length = fread(bytes, 1, sizeof(bytes), file);
            fclose(file);
            return std::string(bytes, length);
        };
        auto text = readIni();
        CHECK(text.starts_with("; personal notes\r\n") && text.ends_with("[Custom]\r\nkeep_this=1"));
        CHECK(text.find("[WaterFX]\r\nwater=0\r\nwater_v2=0\r\n") != text.npos);
        CHECK(text.find("weather_fx_sand=1\r\n") != text.npos);
        CHECK(text.find("ao_grass_strength=0.25\r\n") != text.npos);
        CHECK(Settings::upgradeConfig(path) && readIni() == text);
        CHECK(DeleteFileW(path));
        CHECK(!Settings::upgradeConfig(path) && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES);
    }
    {
        Settings section;
        section.enabled = false;
        section.unlockFps = true;
        section.color = false;
        section.bloom = false;
        section.waterOpacity = .9f;
        section.waterRefraction = .9f;
        section.waterTexture = .9f;
        section.exposure = 1;
        section.bloomScale = 2;
        section.resetBloom();
        CHECK(section.bloomScale == 4 && section.exposure == 1 && section.waterOpacity == .9f &&
              !section.bloom);
        section.resetWater();
        CHECK(section.waterOpacity == Settings{}.waterOpacity && section.exposure == 1);
        CHECK(section.waterRefraction == Settings{}.waterRefraction &&
              section.waterTexture == Settings{}.waterTexture);
        section.resetColor();
        CHECK(section.exposure == 0 && !section.color && !section.enabled && section.unlockFps);
    }
    Settings s;
    {
        Settings clouds;
        const wchar_t *path = L"build/terrain-cloud-settings.ini";
        FILE *legacy = _wfopen(path, L"wb");
        CHECK(legacy && fputs("[SceneFX]\nsky=0\n", legacy) >= 0 && fclose(legacy) == 0);
        CHECK(clouds.load(path) && !clouds.sky && !clouds.terrainClouds &&
              clouds.terrainCloudStyle == 0 && clouds.terrainCloudTint == 0);
        clouds.terrainClouds = true;
        clouds.terrainCloudStyle = 2.8f;
        clouds.terrainCloudTint = 1.9f;
        clouds.language = Language::Spanish;
        clouds.sanitize();
        CHECK(clouds.terrainCloudStyle == 2 && clouds.terrainCloudTint == 2);
        CHECK(clouds.save(path));
        Settings loaded;
        CHECK(loaded.load(path) && loaded == clouds);
        loaded.resetSceneSection(20);
        CHECK(loaded.terrainClouds && loaded.terrainCloudStyle == 0 && loaded.terrainCloudTint == 0 &&
              loaded.language == Language::Spanish && !loaded.sky);
        DeleteFileW(path);
    }
    {
        const wchar_t *path = L"build/tree-settings.ini";
        FILE *legacy = _wfopen(path, L"w");
        CHECK(legacy);
        CHECK(fputs("[SceneFX]\ntrees=1\n", legacy) >= 0);
        CHECK(fclose(legacy) == 0);
        Settings trees;
        CHECK(!trees.trees && !trees.treeAlternativeStyle && trees.treeBark && !trees.treeFoliage && !trees.treeWinterFoliage &&
              !trees.winterGround && !trees.winterProps && !trees.snowDrifts);
        CHECK(trees.load(path) && trees.trees && !trees.treeAlternativeStyle && trees.treeBark && !trees.treeFoliage);
        trees.treeAlternativeStyle=true;
        trees.treeBark=false;trees.treeFoliage=true;trees.treeWinterFoliage=true;
        trees.winterGround=trees.winterProps=true;
        trees.snowDrifts=true;
        CHECK(trees.hasGroundCover()&&!trees.hasGroundVegetation());
        trees.language=Language::Portuguese;
        CHECK(trees.save(L"build/tree-settings.ini"));Settings restored;
        CHECK(restored.load(path)&&restored.trees&&restored.treeAlternativeStyle&&!restored.treeBark&&restored.treeFoliage&&
              restored.treeWinterFoliage&&restored.winterGround&&restored.winterProps&&restored.snowDrifts&&restored.language==trees.language);
        restored.preset(0);
        CHECK(restored.trees&&restored.treeAlternativeStyle&&!restored.treeBark&&restored.treeFoliage&&
              restored.treeWinterFoliage&&restored.winterGround&&restored.winterProps&&restored.snowDrifts&&restored.language==trees.language);
        restored.resetSceneSection(16);CHECK(restored.trees);
        restored.resetSceneSection(18);CHECK(restored.trees&&!restored.treeBark&&restored.treeFoliage);
        DeleteFileW(path);
    }
    {
        Settings grass;CHECK(!grass.grass&&!grass.grassGroundTint&&grass.grassHeight==.55f&&grass.grassQuality==1);
        grass.grass=true;grass.grassSnow=true;grass.grassHeight=10;grass.grassDensity=-1;grass.grassQuality=1.7f;
        grass.grassStyle=.8f;grass.grassGroundTint=true;grass.grassWind=std::numeric_limits<float>::quiet_NaN();grass.language=Language::Russian;grass.sanitize();
        CHECK(grass.grassHeight==1.5f&&grass.grassDensity==.25f&&grass.grassQuality==2&&grass.grassWind==.35f&&grass.grassStyle==1);
        CHECK(grass.save(L"build/grass-settings.ini"));Settings restored;CHECK(restored.load(L"build/grass-settings.ini")&&restored==grass);
        restored.resetSceneSection(16);CHECK(restored.grass&&restored.grassSnow&&!restored.grassGroundTint&&restored.grassHeight==.55f&&restored.language==Language::Russian&&restored.grassStyle==0);
        DeleteFileW(L"build/grass-settings.ini");
    }
    {
        Settings plants;
        CHECK(!plants.hasGroundVegetation()&&plants.understoryGrassFrequency==100&&
              plants.understoryBushFrequency==100&&plants.understoryFlowersFrequency==100&&
              !plants.understoryBushVarieties);
        plants.understoryBushVarieties=true;
        CHECK(!plants.hasUnderstory());
        plants.understoryGrass=true;
        plants.understoryBush=true;
        plants.understoryFlowers=true;
        plants.understoryGrassFrequency=0;
        plants.understoryBushFrequency=400;
        plants.understoryFlowersFrequency=45;
        plants.language=Language::Russian;
        plants.sanitize();
        CHECK(plants.hasUnderstory()&&plants.understoryBushFrequency==300);
        const wchar_t *path=L"build/undergrowth-settings.ini";
        CHECK(plants.save(path));
        Settings restored;
        CHECK(restored.load(path)&&restored==plants);
        restored.resetSceneSection(19);
        CHECK(restored.understoryGrass&&restored.understoryBush&&restored.understoryFlowers&&
              restored.understoryBushVarieties&&
              restored.understoryGrassFrequency==100&&restored.understoryBushFrequency==100&&
              restored.understoryFlowersFrequency==100&&restored.language==Language::Russian);
        DeleteFileW(path);
    }
    {
        Settings materials;
        CHECK(!materials.materials&&materials.materialStrength==.75f&&materials.materialSnow==.75f);
        materials.materials=true;materials.materialRelief=2;materials.materialGlints=-1;
        materials.materialSnow=std::numeric_limits<float>::quiet_NaN();materials.sanitize();
        CHECK(materials.materialRelief==1&&materials.materialGlints==0&&materials.materialSnow==.75f);
        materials.language=Language::Russian;
        CHECK(materials.save(L"build/material-settings.ini"));Settings restored;
        CHECK(restored.load(L"build/material-settings.ini")&&restored==materials);
        restored.resetSceneSection(15);
        CHECK(restored.materials&&restored.materialRelief==.6f&&restored.language==Language::Russian);
        DeleteFileW(L"build/material-settings.ini");
    }
    {
        Settings opt;
        CHECK(!opt.limitShopSigns&&opt.shopSignDistance==40);
        CHECK(!opt.hideDecorativeEffects&&!opt.hideSkillEffects&&!opt.hidePetEffects);
        CHECK(opt.renderPlayers&&opt.renderMonsters&&opt.renderPets&&opt.playerDrawDistance==0&&opt.monsterDrawDistance==0&&opt.petDrawDistance==0);
        CHECK(opt.playerDrawPercent==100&&opt.monsterDrawPercent==100&&opt.petDrawPercent==100);
        opt.renderPlayers=opt.renderMonsters=opt.renderPets=false;
        opt.playerDrawDistance=125;opt.monsterDrawDistance=250;opt.petDrawDistance=35;
        opt.playerDrawPercent=200;opt.monsterDrawPercent=150;opt.petDrawPercent=50;
        opt.hideDecorativeEffects=opt.hideSkillEffects=opt.hidePetEffects=true;
        opt.limitShopSigns=true;opt.shopSignDistance=25;opt.language=Language::Portuguese;
        for(int i=0;i<BuiltInPresetCount;++i){opt.preset(i);CHECK(opt.limitShopSigns&&opt.shopSignDistance==25&&opt.language==Language::Portuguese&&opt.hideDecorativeEffects&&opt.hideSkillEffects&&opt.hidePetEffects);}
        CHECK(!opt.renderPlayers&&!opt.renderMonsters&&!opt.renderPets&&opt.playerDrawDistance==125&&opt.monsterDrawDistance==250&&opt.petDrawDistance==35);
        CHECK(opt.playerDrawPercent==200&&opt.monsterDrawPercent==150&&opt.petDrawPercent==50);
        CHECK(opt.save(L"build/optimization-settings.ini"));
        Settings restored;CHECK(restored.load(L"build/optimization-settings.ini"));
        CHECK(restored==opt);
        opt.playerDrawPercent=std::numeric_limits<float>::quiet_NaN();opt.monsterDrawPercent=-5;opt.petDrawPercent=500;
        opt.sanitize();CHECK(opt.playerDrawPercent==100&&opt.monsterDrawPercent==1&&opt.petDrawPercent==200);
        opt.playerDrawDistance=std::numeric_limits<float>::infinity();opt.monsterDrawDistance=-1;opt.petDrawDistance=2000;
        opt.sanitize();CHECK(opt.playerDrawDistance==0&&opt.monsterDrawDistance==0&&opt.petDrawDistance==1000);
        opt.shopSignDistance=std::numeric_limits<float>::quiet_NaN();opt.sanitize();CHECK(opt.shopSignDistance==40);
        opt.shopSignDistance=200;opt.sanitize();CHECK(opt.shopSignDistance==100);
        opt.shopSignDistance=-5;opt.sanitize();CHECK(opt.shopSignDistance==5);
        FILE *legacy=_wfopen(L"build/optimization-settings.ini",L"wb");CHECK(legacy);
        CHECK(fputs("[Optimization]\nplayer_draw_distance=125\nmonster_draw_distance=250\npet_draw_distance=35\n",legacy)>=0&&fclose(legacy)==0);
        CHECK(restored.load(L"build/optimization-settings.ini")&&restored.playerDrawDistance==125&&restored.monsterDrawDistance==250&&restored.petDrawDistance==35);
        CHECK(restored.playerDrawPercent==100&&restored.monsterDrawPercent==100&&restored.petDrawPercent==100);
        DeleteFileW(L"build/optimization-settings.ini");
    }
    {
        Settings sharp;
        CHECK(!sharp.sharpening && sharp.sharpeningStrength == .45f && sharp.textureContrast == .65f);
        sharp.bloom = sharp.color = false;
        CHECK(!sharp.postEnabled());
        sharp.sharpening = true;
        CHECK(sharp.postEnabled());
        sharp.sharpeningStrength = 0;
        CHECK(!sharp.postEnabled());
        sharp.sharpeningStrength = 2;
        sharp.sanitize();
        CHECK(sharp.sharpeningStrength == 1);
        sharp.sharpeningStrength = -1;
        sharp.sanitize();
        CHECK(sharp.sharpeningStrength == 0);
        sharp.sharpeningStrength = std::numeric_limits<float>::quiet_NaN();
        sharp.sanitize();
        CHECK(sharp.sharpeningStrength == .45f);
        sharp.sharpeningStrength = .8f;
        sharp.textureContrast = 2;
        sharp.sanitize();
        CHECK(sharp.textureContrast == 1);
        sharp.textureContrast = std::numeric_limits<float>::quiet_NaN();
        sharp.sanitize();
        CHECK(sharp.textureContrast == .65f);
        sharp.textureContrast = .9f;
        sharp.language = Language::Russian;
        CHECK(sharp.save(L"build/sharpening-settings.ini"));
        Settings restored;
        CHECK(restored.load(L"build/sharpening-settings.ini") && restored == sharp);
        restored.resetSceneSection(14);
        CHECK(restored.sharpening && restored.sharpeningStrength == .45f && restored.textureContrast == .65f &&
              restored.language == Language::Russian && !restored.color);
        FILE *legacy = _wfopen(L"build/sharpening-settings.ini", L"wb");
        CHECK(legacy);
        fputs("[Color]\nexposure=0.5\n", legacy);
        fclose(legacy);
        CHECK(restored.load(L"build/sharpening-settings.ini"));
        CHECK(!restored.sharpening && restored.sharpeningStrength == .45f &&
              restored.textureContrast == .65f && restored.exposure == .5f);
        DeleteFileW(L"build/sharpening-settings.ini");
    }
    {
        Settings particles;
        CHECK(particles.sfxSmoothAura);
        particles.sfxSmoothAura=false;
        CHECK(!particles.sfxAuraCustomColor);
        CHECK(!particles.sfxWeaponCustomColor);
        CHECK(particles.skateTrailStyle==0&&!particles.skateTrailCustomColor);
        particles.skateTrailStyle=2.2f;
        particles.skateTrailCustomColor=true;
        particles.skateTrailR=1; particles.skateTrailG=.4f; particles.skateTrailB=.1f;
        particles.skateParticleStyle=3.2f;particles.skateParticleCustomColor=true;
        particles.skateParticleR=.2f;particles.skateParticleG=.3f;particles.skateParticleB=.4f;
        particles.sfxWeaponCustomColor=true;particles.sfxWeaponR=.8f;particles.sfxWeaponG=.1f;particles.sfxWeaponB=.3f;
        particles.sfxAuraCustomColor=true;particles.sfxAuraR=18.f/255;particles.sfxAuraG=52.f/255;particles.sfxAuraB=86.f/255;
        particles.language=Language::Portuguese;
        CHECK(particles.save(L"build/aura-color-settings.ini"));
        Settings restoredColor;CHECK(restoredColor.load(L"build/aura-color-settings.ini"));
        CHECK(!restoredColor.sfxSmoothAura);
        CHECK(restoredColor.skateTrailStyle==2&&restoredColor.skateTrailCustomColor&&
              restoredColor.skateTrailR==1&&restoredColor.skateTrailG==.4f&&restoredColor.skateTrailB==.1f);
        CHECK(restoredColor.skateParticleStyle==3&&restoredColor.skateParticleCustomColor&&
              restoredColor.skateParticleR==.2f&&restoredColor.skateParticleG==.3f&&restoredColor.skateParticleB==.4f);
        CHECK(restoredColor.sfxWeaponCustomColor&&restoredColor.sfxWeaponR==.8f&&restoredColor.sfxWeaponG==.1f&&restoredColor.sfxWeaponB==.3f);
        CHECK(restoredColor.sfxAuraCustomColor&&std::abs(restoredColor.sfxAuraR-18.f/255)<.000001f&&
              std::abs(restoredColor.sfxAuraG-52.f/255)<.000001f&&std::abs(restoredColor.sfxAuraB-86.f/255)<.000001f);
        particles.sfxAuraR=2;particles.sfxAuraG=-1;particles.sfxAuraB=std::numeric_limits<float>::quiet_NaN();particles.sanitize();
        CHECK(particles.sfxAuraR==1&&particles.sfxAuraG==0&&particles.sfxAuraB==Settings{}.sfxAuraB);
        particles.resetSceneSection(11);
        CHECK(particles.sfxSmoothAura);
        CHECK(particles.skateTrailStyle==0&&!particles.skateTrailCustomColor);
        CHECK(particles.skateParticleStyle==0&&!particles.skateParticleCustomColor);
        CHECK(!particles.sfxWeaponCustomColor&&particles.sfxWeaponR==Settings{}.sfxWeaponR);
        CHECK(!particles.sfxAuraCustomColor&&particles.sfxAuraR==Settings{}.sfxAuraR&&particles.language==Language::Portuguese);
        FILE *legacyColor=_wfopen(L"build/aura-color-settings.ini",L"wb");CHECK(legacyColor);
        fputs("[SceneFX]\nsfx=1\nsfx_aura=1\n",legacyColor);fclose(legacyColor);
        CHECK(restoredColor.load(L"build/aura-color-settings.ini")&&!restoredColor.sfxAuraCustomColor&&
              restoredColor.sfxAuraR==Settings{}.sfxAuraR);
        DeleteFileW(L"build/aura-color-settings.ini");
        particles.sfx = false;
        particles.sfxIntensity = 8;
        particles.sfxAura = 4;
        particles.sfxWake = -1;
        particles.sfxGlow = std::numeric_limits<float>::quiet_NaN();
        particles.sanitize();
        CHECK(particles.sfxIntensity == 2 && particles.sfxAura == 2 && particles.sfxWake == 0 &&
              particles.sfxGlow == Settings{}.sfxGlow);
        particles.language = Language::Russian;
        particles.resetSceneSection(11);
        CHECK(!particles.sfx && particles.sfxIntensity == Settings{}.sfxIntensity &&
              particles.sfxAura == Settings{}.sfxAura &&
              particles.sfxWake == 0 && particles.language == Language::Russian);
        particles.resetWaterSurface();
        CHECK(particles.sfxWake == Settings{}.sfxWake && !particles.sfx);
        particles.skyDetail=2;particles.skyStars=std::numeric_limits<float>::quiet_NaN();
        particles.sanitize();
        CHECK(particles.skyDetail==1 && particles.skyStars==Settings{}.skyStars);
        particles.resetSceneSection(2);
        CHECK(particles.skyDetail==Settings{}.skyDetail && particles.language==Language::Russian);
        CHECK(particles.save(L"build/sfx-settings.ini"));
        Settings restored;
        CHECK(restored.load(L"build/sfx-settings.ini") && restored == particles);
        DeleteFileW(L"build/sfx-settings.ini");
    }
    {
        Settings environment;
        CHECK(!environment.timeOverride && !environment.weatherOverride && environment.freezeTime);
        environment.timeOverride = true;
        CHECK(!environment.weatherEnabled() && environment.weatherRain && environment.weatherSnow && environment.weatherSand);
        for (int mask=0; mask<8; ++mask) {
            Settings weather;
            weather.weatherFX=true;
            weather.weatherRain=mask&1; weather.weatherSnow=mask&2; weather.weatherSand=mask&4;
            weather.sanitize();
            CHECK(weather.weatherEnabled()==bool(mask) && !weather.weatherOverride);
            CHECK(weather.replaces(Settings::Weather::Rain)==bool(mask&1));
            CHECK(weather.replaces(Settings::Weather::Snow)==bool(mask&2));
            CHECK(weather.replaces(Settings::Weather::Sand)==bool(mask&4));
            CHECK(!weather.replaces(Settings::Weather::None));
            CHECK(weather.save(L"build/weather-settings.ini"));
            Settings loaded;
            CHECK(loaded.load(L"build/weather-settings.ini") && loaded==weather);
            loaded.weatherFX=false;
            CHECK(!loaded.weatherEnabled() && !loaded.replaces(Settings::Weather::Rain));
            loaded.weatherFX=true;
            CHECK(loaded==weather);
        }
        environment.weatherOverride = true;
        environment.freezeTime = false;
        environment.timeMinutes = 1110;
        environment.weatherType = 2;
        environment.snowOvercast = true;
        environment.frostVignette = true;environment.iceWater = true;environment.flarisSummer = true;
        environment.weatherIntensity = 37;
        environment.language = Language::Russian;
        CHECK(environment.save(L"build/environment-settings.ini"));
        Settings restored;
        CHECK(restored.load(L"build/environment-settings.ini") && restored == environment);
        restored.weatherType=3;restored.snowOvercast=false;restored.sanitize();
        CHECK(restored.snowOvercast&&!restored.weatherOverride&&restored.weatherType==0);
        restored.weatherType=3;restored.snowOvercast=false;restored.sanitize();
        CHECK(!restored.snowOvercast&&!restored.weatherOverride&&restored.weatherType==0);
        restored.timeMinutes = 9999;
        restored.weatherType = -10;
        restored.weatherIntensity = std::numeric_limits<float>::quiet_NaN();
        restored.sanitize();
        CHECK(restored.timeMinutes == 1439 && restored.weatherType == 0 && restored.weatherIntensity == 100);
        CHECK(restored.language == Language::Russian);
        FILE *legacy = _wfopen(L"build/environment-legacy.ini", L"wb");
        CHECK(legacy);
        fputs("language=ru\n[Color]\nexposure=0.5\n", legacy);
        fclose(legacy);
        CHECK(restored.load(L"build/environment-legacy.ini"));
        CHECK(!restored.timeOverride && !restored.weatherOverride && restored.exposure == .5f &&
              restored.language == Language::Russian);
    }
    CHECK(s.language == Language::English);
    for (int i = 1; i < static_cast<int>(UiText::Count); ++i) {
        auto text = static_cast<UiText>(i);
        auto en = Translate(Language::English, text);
        for (std::size_t language = 0; language < LanguageCount; ++language) {
            auto translated = Translate(static_cast<Language>(language), text);
#ifndef FENB_DIAGNOSTICS
            if(text==UiText::CaptureFrames || text==UiText::CapturePending){
                CHECK(!*translated);continue;
            }
#endif
            CHECK(*translated);
            CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, translated, -1, nullptr, 0) > 0);
            // Localized printf substitutions must retain their types and ordering.
            const char *original = en, *localized = translated;
            while ((original = strchr(original, '%'))) {
                localized = strchr(localized, '%');
                CHECK(localized && original[1] == localized[1]);
                ++original; ++localized;
            }
            CHECK(!strchr(localized, '%'));
        }
    }
    s.language = Language::Russian;
    CHECK(!s.unlockFps);
    CHECK(!s.backgroundActivity);
    CHECK(!s.multithreadedAnimation);
    CHECK(s.engineOptimizations);
    s.engineOptimizations = false;
    s.unlockFps = true;
    s.backgroundActivity = true;
    s.multithreadedAnimation = true;
    s.bloomScale = 3;
    s.exposure = std::numeric_limits<float>::infinity();
    s.gamma = 0;
    s.threshold = 9;
    s.sanitize();
    CHECK(s.unlockFps && s.multithreadedAnimation);
    CHECK(s.bloomScale == 4 && s.exposure == 0 && s.gamma == .5f && s.threshold == 1);
    auto path = std::wstring(L"build\\settings-roundtrip.ini");
    s.preset(2);
    CHECK(!s.engineOptimizations);
    CHECK(s.language == Language::Russian);
    s.enabled = false;
    s.shadows = -.25f;
    CHECK(s.unlockFps && s.multithreadedAnimation);
    s.water = false;
    CHECK(s.waterV2);
    s.waterV2 = true;
    s.waterWaves = .075f;
    s.waterGlints = 1.4f;
    s.waterOpacity = .3f;
    s.waterRefraction = .72f;
    s.waterTexture = .18f;
    s.waterDepth = .8f;
    s.waterShore = 1.1f;
    s.waterSSR = .9f;
    s.waterSSRQuality = 1;
    s.waterReflectionMethod=2;s.waterReflectionResolution=75;s.waterRaySteps=56;
    s.waterRefinementSteps=10;s.waterTraceDistance=320;s.waterTraceBias=.08f;
    s.waterTraceThickness=1.2f;s.waterReflectionConfidence=.15f;s.waterSoftFallback=false;
    s.preciseWaterDepth = false;
    s.msaaSamples = 4;
    s.waterDepth = .8f;
    s.waterShore = 1.1f;
    s.waterSSR = .9f;
    s.waterSSRQuality = 1;
    s.waterCaustics = .65f;
    s.waterDispersion = .3f;
    s.waterCausticScale = 2;
    s.ssao = true;
    s.sunRays = true;
    s.sky = true;
    s.fog = true;
    s.dof = true;
    s.adaptation = true;
    s.localLighting = true;
    s.characterLights = true;
    s.surfaceReflections = true;
    s.surfaceStrength = .7f;
    s.surfaceRoughness = .8f;
    s.surfaceDistance = 65;
    s.shadowFX=true; s.shadowDetailed=true; s.shadowWorld=false; s.shadowActorLength=1.3f;
    s.shadowSoftness=.33f; s.shadowDistance=36; s.shadowLightDistance=164; s.shadowLighting=.4f;
    s.aoStrength = 3.5f; s.aoGrassStrength=.1f;
    s.fogDensity = .008f;
    s.focusDistance = 48;
    s.maxEV = .7f;
    s.fxaa = true;
    s.smaa = true;
    s.fxaaStrength = .8f;
    s.nightFoliage = .55f;
    CHECK(s.save(path));
    Settings loaded;
    CHECK(loaded.load(path));
    CHECK(loaded.language == Language::Russian);
    CHECK(loaded.unlockFps);
    CHECK(loaded.backgroundActivity);
    CHECK(!loaded.engineOptimizations);
    CHECK(!loaded.preciseWaterDepth);
    CHECK(loaded.msaaSamples == 4 && loaded.fxaa && loaded.smaa && loaded.fxaaStrength == .8f &&
          loaded.nightFoliage == .55f);
    CHECK(loaded.ssao && loaded.sunRays && loaded.sky && loaded.fog && loaded.dof && loaded.adaptation &&
          loaded.localLighting && loaded.characterLights);
    CHECK(loaded.surfaceReflections && loaded.surfaceStrength==.7f && loaded.surfaceRoughness==.8f &&
          loaded.surfaceDistance==65);
    CHECK(loaded.shadowsActive() && loaded.shadowDetailed && !loaded.shadowWorld &&
          loaded.shadowActorLength==1.3f && loaded.shadowSoftness==.33f &&
          loaded.shadowDistance==36 && loaded.shadowLightDistance==164 && loaded.shadowLighting==.4f);
    loaded.shadowActors=false;
    CHECK(!loaded.shadowsActive());
    loaded.shadowDistance=1000; loaded.shadowLightDistance=-1; loaded.shadowSoftness=0; loaded.sanitize();
    CHECK(loaded.shadowDistance==80 && loaded.shadowLightDistance==16 && loaded.shadowSoftness==.1f);
    loaded.resetSceneSection(21);
    CHECK(loaded.shadowDistance==Settings{}.shadowDistance && loaded.shadowLightDistance==110 && loaded.shadowFX);
    loaded.surfaceStrength=2; loaded.surfaceRoughness=-1; loaded.surfaceDistance=1000;
    loaded.sanitize();
    CHECK(loaded.surfaceStrength==1 && loaded.surfaceRoughness==0 && loaded.surfaceDistance==100);
    loaded.resetSceneSection(6);
    CHECK(loaded.localLighting && !loaded.characterLights);
    loaded.resetSceneSection(13);
    CHECK(loaded.surfaceReflections && loaded.surfaceStrength==Settings{}.surfaceStrength &&
          loaded.surfaceRoughness==Settings{}.surfaceRoughness && loaded.surfaceDistance==Settings{}.surfaceDistance);
    CHECK(loaded.aoStrength == 3.5f && loaded.aoGrassStrength==.1f && loaded.fogDensity == .008f && loaded.focusDistance == 48 &&
          loaded.maxEV == .7f);
    loaded.aoGrassStrength=10;loaded.aoStrength=10;loaded.sanitize();
    CHECK(loaded.aoGrassStrength==2 && loaded.aoStrength==4);
    loaded.resetSceneSection(0);
    CHECK(loaded.aoGrassStrength==Settings{}.aoGrassStrength);
    CHECK(loaded.ssao && loaded.aoStrength == Settings{}.aoStrength && loaded.fog);
    CHECK(loaded.waterCaustics == .65f && loaded.waterDispersion == .3f && loaded.waterCausticScale == 2);
    CHECK(!loaded.enabled && loaded.temperature == s.temperature && loaded.shadows == s.shadows);
    CHECK(loaded.waterV2 && loaded.waterActive() && loaded.wakeStrength() == .7f);
    CHECK(!loaded.water && loaded.waterWaves == s.waterWaves && loaded.waterGlints == s.waterGlints &&
          loaded.waterOpacity == s.waterOpacity);
    CHECK(loaded.waterRefraction == s.waterRefraction && loaded.waterTexture == s.waterTexture);
    CHECK(loaded.waterReflectionMethod==2 && loaded.waterReflectionResolution==75 && loaded.waterRaySteps==56 &&
          loaded.waterRefinementSteps==10 && loaded.waterTraceDistance==320 && loaded.waterTraceBias==.08f &&
          loaded.waterTraceThickness==1.2f && loaded.waterReflectionConfidence==.15f && !loaded.waterSoftFallback);
    loaded.resetWaterReflections();
    CHECK(loaded.waterReflectionMethod==Settings{}.waterReflectionMethod && loaded.waterRaySteps==0 &&
          loaded.waterReflectionResolution==100 && loaded.waterSoftFallback && loaded.waterDepth==.8f);
    loaded.waterSSR=s.waterSSR;loaded.waterSSRQuality=s.waterSSRQuality;
    CHECK(loaded.waterDepth == s.waterDepth && loaded.waterShore == s.waterShore &&
          loaded.waterSSR == s.waterSSR && loaded.waterSSRQuality == 1);
    loaded.resetWaterSurface();
    CHECK(loaded.waterSSR == .9f && loaded.waterDepth == .8f);
    loaded.resetWaterScene();
    CHECK(loaded.waterSSR == Settings{}.waterSSR && loaded.waterDepth == Settings{}.waterDepth);
    CHECK(loaded.waterCaustics == 0 && loaded.waterDispersion == Settings{}.waterDispersion &&
          loaded.waterCausticScale == 4);
    FILE *file = _wfopen(path.c_str(), L"wb");
    CHECK(file);
    fputs("unlock_fps=1\nexposure=nan\ngamma=0\nbloom_scale=1e35\nsaturation=999\nunknown=3\nwater_length="
          "0\nwater_waves=99\nwater_opacity=nan\n",
          file);
    fclose(file);
    CHECK(loaded.load(path));
    CHECK(loaded.language == Language::English); // Existing configs without a language use English.
    CHECK(loaded.unlockFps);                     // Explicit opt-in uses the simulation-aware unlock.
    CHECK(loaded.waterRefraction == Settings{}.waterRefraction &&
          loaded.waterTexture == Settings{}.waterTexture);
    CHECK(loaded.exposure == 0 && loaded.gamma == .5f && loaded.bloomScale == 4 && loaded.saturation == 2);
    CHECK(loaded.waterLength == 1 && loaded.waterWaves == .15f && loaded.waterOpacity == .55f);
    CHECK(loaded.waterReflectionMethod==-1 && loaded.waterRaySteps==0 && loaded.waterReflectionResolution==100);
    loaded.waterReflectionMethod=99;loaded.waterReflectionResolution=60;loaded.waterRaySteps=999;
    loaded.waterRefinementSteps=-10;loaded.waterTraceDistance=-1;loaded.waterTraceBias=5;
    loaded.waterTraceThickness=0;loaded.waterReflectionConfidence=1;
    loaded.sanitize();
    CHECK(loaded.waterReflectionMethod==2 && loaded.waterReflectionResolution==100 && loaded.waterRaySteps==64 &&
          loaded.waterRefinementSteps==4 && loaded.waterTraceDistance==16 && loaded.waterTraceBias==.5f &&
          loaded.waterTraceThickness==.5f && loaded.waterReflectionConfidence==.75f);
    CHECK(!loaded.save(L"build\\missing-directory\\config.ini"));
    Settings before = loaded;
    CHECK(!loaded.load(L"build\\missing-file.ini"));
    CHECK(loaded.saturation == before.saturation);
    s.unlockFps = true;
    CHECK(s.save(path));
    CHECK(loaded.load(path) && loaded.unlockFps && loaded.multithreadedAnimation);
    file = _wfopen(path.c_str(), L"rb");
    CHECK(file);
    bool safeUnlock = false;
    char line[256];
    while (fgets(line, sizeof(line), file))
        if (!strcmp(line, "unlock_fps=1\n"))
            safeUnlock = true;
    fclose(file);
    CHECK(safeUnlock);
    s.unlockFps = true;
    s.preset(1);
    CHECK(s.unlockFps && s.multithreadedAnimation);
    CHECK(!s.preciseWaterDepth);
    CHECK(s.msaaSamples == 4);
    CHECK(s.language == Language::Russian);
    file = _wfopen(path.c_str(), L"wb");
    CHECK(file);
    fputs("[General]\nlanguage=unsupported\nexposure=0.5\n", file);
    fclose(file);
    CHECK(loaded.load(path));
    CHECK(loaded.language == Language::English && loaded.exposure == .5f);
    loaded.language = static_cast<Language>(42);
    loaded.sanitize();
    CHECK(loaded.language == Language::English);
    CHECK(loaded.save(path));
    s.language = Language::Russian;
    CHECK(s.load(path) && s.language == Language::English);
    for (std::size_t i = 0; i < LanguageCount; ++i) {
        Settings localized;
        localized.language = static_cast<Language>(i);
        localized.sanitize();
        CHECK(localized.language == static_cast<Language>(i));
        CHECK(localized.save(path));
        CHECK(loaded.load(path) && loaded.language == localized.language);
        for (int preset = 0; preset < BuiltInPresetCount; ++preset) {
            loaded.preset(preset);
            CHECK(loaded.language == localized.language);
        }
        loaded.resetSceneSection(0); loaded.resetWater();
        CHECK(loaded.language == localized.language);
    }
    CHECK(!strcmp(Translate(static_cast<Language>(-1), UiText::Profile), "Profile"));
    Settings shipped;
    CHECK(shipped.load(L"config/FENB.ini"));
    CHECK(shipped.matchingPreset()==-1);
    CHECK(BuiltInPresetCount==4);
    Settings detailed,simple,mid,low;
    detailed.preset(0);simple.preset(1);mid.preset(2);low.preset(3);
    CHECK(detailed.grass && detailed.grassStyle==0 && simple.grassStyle==1);
    auto comparable=detailed;comparable.grassStyle=1;
    CHECK(comparable==simple);
    CHECK(simple.waterV2 && !simple.water && simple.shadowFX && !simple.shadowDetailed &&
          simple.shadowDistance==60 && simple.shadowLightDistance==130 && simple.ssao &&
          simple.aoStrength==1.9f && simple.aoGrassStrength==.25f && simple.grassQuality==2 &&
          simple.grassDistance==40 && simple.grassDensity==1.25f && simple.surfaceReflections &&
          simple.smaa && !simple.color && simple.terrainClouds && simple.terrainCloudTint==1);
    CHECK(mid.grass && mid.grassStyle==1 && mid.grassQuality==1 && mid.grassDistance<simple.grassDistance &&
          mid.shadowFX && mid.shadowDistance<simple.shadowDistance && mid.waterV2 && !mid.dof &&
          mid.waterReflectionResolution==75 && !mid.sceneQuality && mid.ssao);
    CHECK(!low.grass && !low.shadowFX && !low.ssao && !low.surfaceReflections && low.fxaa &&
          !low.smaa && !low.waterV2 && low.water && !low.localLighting && low.sky);
    for (int i=0;i<BuiltInPresetCount;++i) {
        Settings look;
        look.sfxAuraCustomColor=look.sfxWeaponCustomColor=true;
        look.skateParticleCustomColor=true;
        look.preset(BuiltInProfileOrder[i]);
        CHECK(look.matchingPreset()==i && !look.sfxAuraCustomColor && !look.sfxWeaponCustomColor);
        CHECK(look.sfx && look.skateTrailStyle==4 && !look.skateTrailCustomColor &&
              look.skateParticleStyle==0 && !look.skateParticleCustomColor &&
              look.skateParticleR==.855630f && look.skateParticleG==.630887f && look.skateParticleB==0);
    }
    for (int index = 0; index < BuiltInPresetCount; ++index) {
        Settings controls;
        controls.enabled = false;
        controls.customCursor = false;
        controls.interfaceMotion = false;
        controls.unlockFps = true;
        controls.backgroundActivity = true;
        controls.msaaSamples = 8;
        controls.language = Language::Russian;
        controls.preciseWaterDepth = false;
        controls.timeOverride = controls.weatherOverride = true;
        controls.timeMinutes = 1193;
        controls.freezeTime = false;
        controls.weatherType = 2;
        controls.weatherIntensity = 38;
        controls.weatherFX = true; controls.weatherRain = false;
        controls.snowOvercast = true;
        controls.frostVignette = true;controls.iceWater = true;controls.flarisSummer = true;
        auto profile = controls;
        profile.preset(index);
        CHECK(profile.matchingPreset() == index);
        auto sanitized = profile;
        sanitized.sanitize();
        CHECK(sanitized == profile);
        auto retained = Settings{};
        retained.preserveControls(profile);
        CHECK(retained == controls);
        CHECK(profile.save(path));
        auto roundTrip = profile;
        CHECK(roundTrip.load(path));
        CHECK(roundTrip == profile);
        for (int other = 0; other < index; ++other) {
            auto different = controls;
            different.preset(other);
            CHECK(different != profile);
        }
        profile.exposure += .01f;
        CHECK(profile.matchingPreset() == -1);
    }
    DeleteFileW(path.c_str());
    puts("PASS: config round-trip, sanitization, corrupt values, failed IO.");
}
