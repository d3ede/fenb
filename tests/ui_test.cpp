#include "runtime.hpp"
#include "ui_branding.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_dx9.h"
#include "ui_fonts.hpp"
#include "native_patch.hpp"
#include "gdiplus_compat.hpp"
#include <cstdio>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            printf("FAIL %d: %s\n", __LINE__, #x);                                                           \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
std::wstring ModuleDirectory() {
    wchar_t p[32768]{};
    GetCurrentDirectoryW(32768, p);
    return std::wstring(p) + L"\\build\\runtime-test-data\\";
}
void Log(const char *) {}
bool HeaderTexture(IDirect3DDevice9 *device, const wchar_t *path, Com<IDirect3DTexture9> &texture,
                   float &aspect) {
    FILE *file = _wfopen(path, L"rb");
    if (!file)
        return false;
    UINT dimensions[2]{};
    bool valid = fread(dimensions, sizeof(UINT), 2, file) == 2 && dimensions[0] && dimensions[1] &&
                 dimensions[0] <= 512 && dimensions[1] <= 256;
    std::vector<unsigned char> pixels(valid ? size_t(dimensions[0]) * dimensions[1] * 4 : 0);
    valid = valid && fread(pixels.data(), 1, pixels.size(), file) == pixels.size() && fgetc(file) == EOF;
    fclose(file);
    if (!valid || FAILED(device->CreateTexture(dimensions[0], dimensions[1], 1, 0, D3DFMT_A8R8G8B8,
                                               D3DPOOL_MANAGED, texture.out(), nullptr)))
        return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(texture->LockRect(0, &lock, nullptr, 0)))
        return false;
    for (UINT y = 0; y < dimensions[1]; ++y)
        memcpy(static_cast<unsigned char *>(lock.pBits) + size_t(y) * lock.Pitch,
               pixels.data() + size_t(y) * dimensions[0] * 4, size_t(dimensions[0]) * 4);
    texture->UnlockRect(0);
    aspect = float(dimensions[0]) / dimensions[1];
    return true;
}
bool Screenshot(IDirect3DDevice9 *d, const wchar_t *path) {
    Com<IDirect3DSurface9> bb, read, resolved;
    d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, bb.out());
    D3DSURFACE_DESC desc{};
    if (FAILED(bb->GetDesc(&desc)))
        return false;
    IDirect3DSurface9 *source = bb;
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        if (FAILED(d->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE,
                                         0, FALSE, resolved.out(), nullptr)) ||
            FAILED(d->StretchRect(bb, nullptr, resolved, nullptr, D3DTEXF_NONE)))
            return false;
        source = resolved;
    }
    if (FAILED(d->CreateOffscreenPlainSurface(800, 600, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, read.out(),
                                              nullptr)) ||
        FAILED(d->GetRenderTargetData(source, read)))
        return false;
    D3DLOCKED_RECT l{};
    if (FAILED(read->LockRect(&l, nullptr, D3DLOCK_READONLY)))
        return false;
    Gdiplus::GdiplusStartupInput startup;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &startup, nullptr);
    UINT n = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&n, &size);
    std::vector<BYTE> codecs(size);
    auto *c = (Gdiplus::ImageCodecInfo *)codecs.data();
    Gdiplus::GetImageEncoders(n, size, c);
    CLSID png{};
    for (UINT i = 0; i < n; ++i)
        if (!wcscmp(c[i].MimeType, L"image/png"))
            png = c[i].Clsid;
    bool ok = false;
    {
        Gdiplus::Bitmap image(800, 600, l.Pitch, PixelFormat32bppRGB, (BYTE *)l.pBits);
        ok = image.Save(path, &png, nullptr) == Gdiplus::Ok;
    }
    Gdiplus::GdiplusShutdown(token);
    read->UnlockRect();
    return ok;
}
struct UpdateTestAccess {
    static void mod(Updater& updater) { updater.status_.modLayout=true; }
    static void set(Updater &updater, UpdateState state, const char *version = "", bool rollback = false) {
        updater.status_ = {state, version, rollback};
    }
};
int main(int argc,char **argv) {
    const bool nativeOptimization=argc==2&&!std::strcmp(argv[1],"--native-optimization");
    CHECK(argc==1||nativeOptimization);
    struct ClientFixture {
        HMODULE module=nullptr;
        ~ClientFixture(){if(module){native_patch::imageOverride=nullptr;FreeLibrary(module);}}
    } client;
    if(nativeOptimization) {
        const auto length=GetEnvironmentVariableW(L"FENB_TEST_NATIVE_IMAGE",nullptr,0);
        CHECK(length>1);
        std::wstring path(length,L'\0');
        CHECK(GetEnvironmentVariableW(L"FENB_TEST_NATIVE_IMAGE",path.data(),length)==length-1);
        client.module=LoadLibraryExW(path.c_str(),nullptr,DONT_RESOLVE_DLL_REFERENCES);
        CHECK(client.module);
        native_patch::imageOverride=client.module;
    }
    CreateDirectoryW(ModuleDirectory().c_str(), nullptr);
    // The embedded fallback must remain usable without a Windows font file.
    ImGui::CreateContext();
    auto fallback = LoadPanelFonts(L"build/runtime-test-data/missing-ui-font.ttf");
    CHECK(fallback.regular && fallback.emphasis && fallback.regular != fallback.emphasis);
    for (auto *font : {fallback.regular, fallback.emphasis})
        for (ImWchar glyph : {ImWchar('A'), ImWchar(0x416), ImWchar(0xf1), ImWchar(0xe7), ImWchar(0xe3)})
            CHECK(font->GetFontBaked(13)->FindGlyphNoFallback(glyph));
    ImGui::DestroyContext();
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FENBUITest";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"Native UI tests", WS_OVERLAPPEDWINDOW, 0, 0, 800, 600,
                                nullptr, nullptr, wc.hInstance, nullptr);
    Com<IDirect3D9> root;
    root.p = Direct3DCreate9(D3D_SDK_VERSION);
    CHECK(root.p);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;
    pp.BackBufferWidth = 800;
    pp.BackBufferHeight = 600;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.hDeviceWindow = window;
    Com<IDirect3DDevice9> d;
    CHECK(SUCCEEDED(
        root->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, d.out())));
    Runtime r(d);
    r.configPath = ModuleDirectory() + L"ui-test.ini";
    r.settings = Settings{};
    r.visible = true;
    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {800, 600};
    io.DeltaTime = .06f;
    io.ConfigInputTrickleEventQueue = false;
    const auto fonts = LoadPanelFonts();
    CHECK(fonts.regular && fonts.emphasis && fonts.regular != fonts.emphasis);
    CHECK(ImGui_ImplDX9_Init(d));
    const PanelBranding *activeBranding = nullptr;
    auto frame = [&]() {
        ImGui_ImplDX9_NewFrame();
        ImGui::NewFrame();
        if (activeBranding)
            DrawPanel(r, *activeBranding);
        else
            DrawPanel(r);
        ImGui::Render();
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff272c36, 1, 0);
        d->BeginScene();
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        d->EndScene();
    };
    auto mouse = [&](float x, float y, bool down) {
        io.AddMousePosEvent(x, y);
        io.AddMouseButtonEvent(0, down);
        frame();
    };
    auto click = [&](float x, float y) {
        mouse(x, y, true);
        mouse(x, y, false);
    };
    frame(); frame();
    auto *panel=ImGui::FindWindowByName("FENB");
    CHECK(panel && panel->Pos.x==120 && panel->Pos.y==30);
    // The custom pointer also covers client space outside the panel and restores the native fallback.
    io.AddMousePosEvent(30,30);frame();
    CHECK(ImGui::GetMouseCursor()==ImGuiMouseCursor_None);
    CHECK(ImGui::GetForegroundDrawList()->VtxBuffer.Size>0);
    CHECK(Screenshot(d,L"build/FENB-custom-pointer.png"));
    r.settings.customCursor=false;frame();
    CHECK(ImGui::GetMouseCursor()!=ImGuiMouseCursor_None);
    r.settings.customCursor=true;io.AddMousePosEvent(-FLT_MAX,-FLT_MAX);frame();
    auto child = [&]() -> ImGuiWindow * {
        for(auto *w:ImGui::GetCurrentContext()->Windows)
            if(w->ParentWindow==panel && strstr(w->Name,"adjustments")) return w;
        return nullptr;
    };
    auto activate = [&](ImGuiWindow *w,const char *id) {
        ImGui::ActivateItemByID(w->GetID(id)); frame(); frame();
    };
    auto input = [&](const char *text) {
        io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_A,true);frame();
        io.AddKeyEvent(ImGuiKey_A,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);
        io.AddInputCharactersUTF8(text);frame();
        io.AddKeyEvent(ImGuiKey_Enter,true);frame();io.AddKeyEvent(ImGuiKey_Enter,false);frame();
    };
    // Header controls retain stable IDs independent of language and subpage titles.
    activate(panel,"materials-tab");CHECK(r.editorPage==8);
    activate(panel,"world-tab");CHECK(r.editorPage==4);
    activate(panel,"image-tab");CHECK(r.editorPage==0);
    for (std::size_t i : {1u, 2u, 3u, 0u}) {
        activate(panel,"##language");
        CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        auto *languagePopup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        auto option=ImHashStr("###option",0,ImHashStr(LanguageCodes[i],0,languagePopup->IDStack.back()));
        ImGui::ActivateItemByID(option);frame();frame();
        CHECK(r.settings.language==static_cast<Language>(i));
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.empty());
    }
    CHECK(child());
    ImGuiWindow *popup=nullptr;
    auto activeWindow=[&](const char *fragment)->ImGuiWindow*{
        for(auto *w:ImGui::GetCurrentContext()->Windows)if(w->Active&&strstr(w->Name,fragment))return w;
        return nullptr;
    };
    auto navigation=[&](){return activeWindow("/items_");};
    auto inspector=[&](){return activeWindow("/panel-inspector-");};
    auto scoped=[&](ImGuiWindow *w,const char *scope,const char *id){return ImHashStr(id,0,w->GetID(scope));};
    auto selectItem=[&](const char *id){ImGui::ActivateItemByID(scoped(navigation(),id,"select"));frame();frame();};
    auto control=[&](const char *scope,const char *id){ImGui::ActivateItemByID(scoped(inspector(),scope,id));frame();frame();};
    auto numeric=[&](const char *scope,float &value){const void *pointer=&value;auto row=ImHashData(&pointer,sizeof(pointer),inspector()->GetID(scope));return ImHashStr("##value",0,row);};
    if(nativeOptimization) {
        CHECK(r.shopOptimizationSupported()&&r.nativeEffectOptimizationSupported()&&
            r.petEffectOptimizationSupported()&&r.actorVisibilitySupported());
        CreateDirectoryW(L"build/ui-native-optimization",nullptr);
        r.editorPage=7;r.editorSelection[7]=3;frame();frame();
        for(std::size_t language=0;language<LanguageCount;++language) {
            r.settings.language=static_cast<Language>(language);frame();frame();
            for(bool graphics:{false,true}) {
                r.settings.enabled=graphics;frame();frame();
                for(const auto &[id,member]:std::array<std::pair<const char *,bool Settings::*>,7>{{
                    {"shops",&Settings::limitShopSigns},{"decorative",&Settings::hideDecorativeEffects},
                    {"skills",&Settings::hideSkillEffects},{"pets",&Settings::hidePetEffects},
                    {"visible-players",&Settings::renderPlayers},{"visible-monsters",&Settings::renderMonsters},
                    {"visible-pets",&Settings::renderPets}}}) {
                    selectItem(id);const bool previous=r.settings.*member;
                    control(id,"enabled");CHECK((r.settings.*member)==!previous);
                    CHECK(r.settings.enabled==graphics&&r.settings.language==static_cast<Language>(language));
                    if(!graphics&&!std::strcmp(id,"pets")) {
                        const std::wstring locale(LanguageCodes[language],LanguageCodes[language]+2);
                        CHECK(Screenshot(d,(L"build/ui-native-optimization/"+locale+L"-pets.png").c_str()));
                    }
                    control(id,"enabled");CHECK((r.settings.*member)==previous);
                }
            }
        }
        ImGui_ImplDX9_Shutdown();ImGui::DestroyContext();DestroyWindow(window);DeleteFileW(r.configPath.c_str());
        puts("PASS: all seven native optimization controls toggle with graphics on/off in every locale using the mapped client ABI; no client callback executed.");
        return 0;
    }
    CHECK(r.editorSelection[0]==6 && inspector());
    const auto body=inspector()->Pos;
    const float width=inspector()->Size.x, rowY=body.y+34;
    r.settings.exposure=.8f;frame();
    click(body.x+115,rowY+31);mouse(body.x+115,rowY+31,true);
    CHECK(r.settings.exposure==0);frame();CHECK(r.settings.exposure==0);mouse(body.x+115,rowY+31,false);
    click(body.x+width-30,rowY+11);CHECK(std::abs(r.settings.exposure-.01f)<.00001f);
    click(body.x+width-107,rowY+11);CHECK(r.settings.exposure==0);
    ImGui::ActivateItemByID(numeric("tone",r.settings.exposure));frame();input("0.75");CHECK(std::abs(r.settings.exposure-.75f)<.0001f);
    click(body.x+width-11,rowY+11);CHECK(r.settings.exposure==0);
    r.settings.exposure=.8f;r.settings.waterOpacity=.7f;r.settings.language=Language::Russian;frame();
    control("tone","reset-section");CHECK(r.settings.exposure==0&&r.settings.waterOpacity==.7f&&r.settings.language==Language::Russian);
    r.settings.language=Language::English;frame();
    const auto beforeNavigation=r.settings;
    selectItem("shadowfx");CHECK(r.editorPage==10 && !r.settings.shadowFX);
    activate(activeWindow("/panel-navigation_"),"shadow-master");
    CHECK(r.settings.shadowFX);
    selectItem("shadow-actors");control("shadow-actors","enabled");CHECK(!r.settings.shadowActors);
    control("shadow-actors","enabled");r.settings.shadowActorLength=1.6f;
    control("shadow-actors","reset-section");CHECK(r.settings.shadowActorLength==1 && r.settings.shadowActors);
    activate(activeWindow("/panel-navigation_"),"shadow-master");
    activate(child(),"back");
    selectItem("weatherfx");CHECK(r.editorPage==11 && !r.settings.weatherFX);
    control("weatherfx","weather-master");
    CHECK(r.settings.weatherFX && r.settings.weatherRain && r.settings.weatherSnow && r.settings.weatherSand);
    control("weatherfx","snow");
    CHECK(r.settings.weatherRain && !r.settings.weatherSnow && r.settings.weatherSand);
    control("weatherfx","rain");
    CHECK(!r.settings.weatherRain && !r.settings.weatherSnow && r.settings.weatherSand);
    control("weatherfx","weather-master");
    CHECK(!r.settings.weatherFX && !r.settings.weatherRain && !r.settings.weatherSnow && r.settings.weatherSand);
    control("weatherfx","rain");control("weatherfx","snow");
    control("weatherfx","sand");CHECK(!r.settings.weatherSand);control("weatherfx","sand");
    activate(child(),"back");
    selectItem("water");CHECK(r.editorPage==1);selectItem("method");CHECK(r.editorSelection[1]==6);
    CHECK(r.settings==beforeNavigation);
    control("method","##reflection-method");CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
    auto *methodPopup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;int methodChoice=2;
    ImGui::ActivateItemByID(ImHashStr("###option",0,ImHashData(&methodChoice,sizeof(methodChoice),methodPopup->IDStack.back())));frame();frame();
    CHECK(r.settings.waterReflectionMethod==2&&r.settings.waterSSRQuality==1);
    activate(child(),"back");CHECK(r.editorPage==0);
    selectItem("scene");CHECK(r.editorPage==2);
    r.settings.dof=false;frame();selectItem("dof");CHECK(r.sceneSelection==7&&!r.settings.dof);
    control("dof","enabled");CHECK(r.settings.dof);control("dof","enabled");CHECK(!r.settings.dof);
    r.settings.language=Language::Spanish;r.settings.aoStrength=1.2f;selectItem("ssao");control("ssao","reset-section");
    CHECK(r.settings.aoStrength==Settings{}.aoStrength&&r.settings.language==Language::Spanish);
    activate(child(),"back");selectItem("optimization");CHECK(r.editorPage==7);
    CHECK(r.editorSelection[7]==0);
    for(const char *duplicate:{"background","fps","effects"}){selectItem(duplicate);CHECK(r.editorSelection[7]==0);}
    CHECK(!r.nativeEffectOptimizationSupported());
    selectItem("decorative");CHECK(!r.settings.hideDecorativeEffects);control("decorative","enabled");CHECK(!r.settings.hideDecorativeEffects);
    selectItem("skills");CHECK(!r.settings.hideSkillEffects);control("skills","enabled");CHECK(!r.settings.hideSkillEffects);
    selectItem("pets");CHECK(!r.petEffectOptimizationSupported()&&!r.settings.hidePetEffects);control("pets","enabled");CHECK(!r.settings.hidePetEffects);
    r.settings.hidePetEffects=true;frame();control("pets","enabled");CHECK(!r.settings.hidePetEffects&&!r.settings.hideSkillEffects);
    selectItem("skills");r.settings.hideSkillEffects=true;frame();control("skills","enabled");CHECK(!r.settings.hideSkillEffects&&!r.settings.hideDecorativeEffects);
    CHECK(!r.actorVisibilitySupported());
    for(const auto &[id,value]:std::array<std::pair<const char *,bool *>,3>{{
        {"visible-players",&r.settings.renderPlayers},{"visible-monsters",&r.settings.renderMonsters},{"visible-pets",&r.settings.renderPets}}}) {
        selectItem(id);CHECK(*value);control(id,"enabled");CHECK(*value);
        *value=false;frame();control(id,"enabled");CHECK(*value); // Can restore native defaults on unsupported clients.
    }
    selectItem("shops");CHECK(!r.settings.limitShopSigns);CHECK(!r.shopOptimizationSupported());control("shops","enabled");CHECK(!r.settings.limitShopSigns);
    r.settings.language=Language::English;activate(child(),"back");selectItem("aa");CHECK(r.editorPage==3);
    r.settings.fxaa=true;r.settings.smaa=false;r.settings.msaaSamples=4;frame();
    selectItem("smaa");control("smaa","enabled");CHECK(r.settings.smaa&&!r.settings.fxaa&&r.settings.msaaSamples==4);
    selectItem("fxaa");control("fxaa","enabled");CHECK(r.settings.fxaa&&!r.settings.smaa&&r.settings.msaaSamples==4);
    r.settings.msaaSamples=0;

    // Both client controls stay visible, with stable IDs outside the actions menu.
    CHECK(!r.fpsUnlockSupported());click(638,556);CHECK(!r.settings.unlockFps);
    CHECK(!r.animationSupported());
    activate(panel,"multithreaded-animation");CHECK(!r.settings.multithreadedAnimation);
    r.settings.multithreadedAnimation=true;frame();
    activate(panel,"multithreaded-animation");CHECK(!r.settings.multithreadedAnimation);
    r.settings.multithreadedAnimation=true;frame();
    CHECK(!r.backgroundActivitySupported());
    activate(panel,"background-activity");CHECK(!r.settings.backgroundActivity);
    r.settings.backgroundActivity=true;frame();
    activate(panel,"background-activity");CHECK(!r.settings.backgroundActivity && !r.settings.unlockFps);
    r.settings.backgroundActivity=true;frame();
    r.editorPage=0;frame();
    activate(panel,"menu");CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
    popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    auto appearance="###text-"+std::to_string(static_cast<int>(UiText::V2Appearance));
    activate(popup,appearance.c_str());CHECK(r.editorPage==5);
    r.settings.customCursor=true;r.settings.interfaceMotion=true;frame();
    control("cursor","enabled");CHECK(!r.settings.customCursor);
    selectItem("motion");control("motion","enabled");CHECK(!r.settings.interfaceMotion);
    r.save();Settings saved;CHECK(saved.load(r.configPath));
    CHECK(!saved.customCursor && !saved.interfaceMotion && saved.backgroundActivity && saved.multithreadedAnimation && !saved.unlockFps);
    // Reset all and preset loads preserve appearance, language and client controls.
    for (std::size_t i=0;i<LanguageCount;++i) {
        r.settings.language=static_cast<Language>(i);r.settings.exposure=.4f;frame();
        activate(panel,"reset-all");
        CHECK(r.settings.language==static_cast<Language>(i) && !r.settings.customCursor && !r.settings.interfaceMotion);
        CHECK(r.settings.exposure==0);
        CHECK(r.settings.backgroundActivity && r.settings.multithreadedAnimation && !r.settings.unlockFps);
    }
    r.settings.language=Language::Russian;
    r.editorPage=0;frame();
    activate(panel,"+###create-profile");
    CHECK(ImGui::IsPopupOpen("saveProfile",ImGuiPopupFlags_AnyPopupId));
    popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    click(popup->Pos.x+40,popup->Pos.y+49);io.AddInputCharactersUTF8("Тест воды");frame();
    click(popup->Pos.x+60,popup->Pos.y+82);frame();
    CHECK(saved.load(ModuleDirectory()+L"FENB-presets\\Тест воды.ini"));
    CHECK(saved.language==Language::Russian);
    r.settings.exposure=.63f;frame();
    click(360,96);frame();CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
    popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    activate(popup,"Тест воды");
    CHECK(r.settings.exposure==saved.exposure && r.settings.language==Language::Russian);
    for(int i=0;i<BuiltInPresetCount;++i) {
        click(360,96);frame();CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        auto id="###text-"+std::to_string(static_cast<int>(BuiltInProfileNames[i]));
        activate(popup,id.c_str());CHECK(r.settings.matchingPreset()==i);
        CHECK(r.settings.language==Language::Russian && !r.settings.customCursor && !r.settings.interfaceMotion);
    }
    r.editorPage=0;r.resetEditorSelection=true;frame();frame();CHECK(r.editorSelection[0]==6&&r.sceneSelection==0);
    CreateDirectoryW(L"build/ui-integrated",nullptr);
    r.settings.water=true;io.AddMousePosEvent(-FLT_MAX,-FLT_MAX);frame();
    for(int language=0;language<static_cast<int>(LanguageCount);++language){
        r.settings.language=static_cast<Language>(language);
        const std::wstring locale(LanguageCodes[language],LanguageCodes[language]+2);
        r.settings.preset(BuiltInProfileOrder[2]);r.selectedBuiltIn=BuiltInProfileOrder[2];
        r.selectedProfile.clear();frame();frame();
        activate(panel,"##profile");frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-profiles.png").c_str()));
        popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        auto midRangeId="###text-"+std::to_string(static_cast<int>(UiText::MidRangeProfile));
        activate(popup,midRangeId.c_str());
        CHECK(r.settings.matchingPreset()==BuiltInProfileOrder[2] &&
              r.settings.language==static_cast<Language>(language) && r.settings.grassStyle==1);
        r.editorPage=4;frame();frame();
        selectItem("clouds");CHECK(r.editorSelection[4]==2);
        CHECK(r.settings.terrainClouds);
        control("clouds","enabled");CHECK(!r.settings.terrainClouds);
        const auto selectCloudOption = [&](int value) {
            auto &stack = ImGui::GetCurrentContext()->OpenPopupStack;
            if (stack.empty() || !stack.back().Window)
                return false;
            const auto scope = stack.back().Window->IDStack.back();
            ImGui::ActivateItemByID(ImHashStr("###option", 0, ImHashData(&value, sizeof(value), scope)));
            frame();frame();
            return stack.empty();
        };
        control("clouds","enabled");CHECK(r.settings.terrainClouds);
        control("clouds","##terrain-cloud-style");
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-terrain-cloud-styles.png").c_str()));
        CHECK(selectCloudOption(0)&&r.settings.terrainCloudStyle==0);
        control("clouds","##terrain-cloud-tint");
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-terrain-cloud-tints.png").c_str()));
        CHECK(selectCloudOption(2)&&r.settings.terrainCloudTint==2);
        control("clouds","##terrain-cloud-style");
        CHECK(selectCloudOption(2)&&r.settings.terrainCloudStyle==2&&r.settings.terrainCloudTint==2);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-terrain-clouds.png").c_str()));
        control("clouds","enabled");
        CHECK(!r.settings.terrainClouds&&r.settings.terrainCloudStyle==2&&r.settings.terrainCloudTint==2);
        control("clouds","##terrain-cloud-style");
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.empty());
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-terrain-clouds-off.png").c_str()));
        control("clouds","enabled");
        CHECK(r.settings.terrainClouds&&r.settings.terrainCloudStyle==2&&r.settings.terrainCloudTint==2);
        control("clouds","reset-section");
        CHECK(r.settings.terrainClouds&&r.settings.terrainCloudStyle==0&&r.settings.terrainCloudTint==0&&
              r.settings.language==static_cast<Language>(language));
        selectItem("snow");CHECK(r.editorSelection[4]==3);
        selectItem("trees");
        r.settings.trees=false;r.settings.treeBark=true;r.settings.treeAlternativeStyle=false;
        r.settings.treeFoliage=r.settings.treeWinterFoliage=false;frame();
        control("trees","tree-alternative-style");CHECK(!r.settings.treeAlternativeStyle);
        control("trees","tree-bark");CHECK(r.settings.treeBark);
        control("trees","tree-foliage");CHECK(!r.settings.treeFoliage);
        control("trees","enabled");CHECK(r.settings.trees);
        control("trees","tree-alternative-style");
        CHECK(r.settings.treeAlternativeStyle&&r.settings.treeBark&&!r.settings.treeFoliage);
        control("trees","tree-bark");CHECK(!r.settings.treeBark&&!r.settings.treeFoliage);
        control("trees","tree-foliage");CHECK(!r.settings.treeBark&&r.settings.treeFoliage);
        control("trees","tree-bark");CHECK(r.settings.treeBark&&r.settings.treeFoliage);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-trees.png").c_str()));
        io.AddMousePosEvent(panel->Pos.x+panel->Size.x-36,panel->Pos.y+254);
        for(int hover=0;hover<12;++hover)frame();
        CHECK(activeWindow("##Tooltip"));
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-tree-foliage-help.png").c_str()));
        io.AddMousePosEvent(-FLT_MAX,-FLT_MAX);frame();
        selectItem("snow");
        r.settings.trees=r.settings.winterGround=r.settings.winterProps=r.settings.grassSnow=false;frame();
        r.settings.snowDrifts=r.settings.snowOvercast=r.settings.frostVignette=r.settings.iceWater=r.settings.flarisSummer=false;frame();
        control("snow","frost-vignette");CHECK(r.settings.frostVignette);
        r.settings.water=false;control("snow","water-ice");CHECK(r.settings.iceWater&&!r.settings.water);
        r.settings.treeWinterFoliage=r.settings.winterGround=r.settings.winterProps=r.settings.grassSnow=r.settings.snowDrifts=true;
        control("snow","flaris-summer");
        CHECK(r.settings.flarisSummer&&!r.settings.treeWinterFoliage&&!r.settings.winterGround&&!r.settings.winterProps&&!r.settings.grassSnow&&!r.settings.snowDrifts);
        CHECK(r.settings.iceWater&&r.settings.frostVignette);control("snow","flaris-summer");CHECK(!r.settings.flarisSummer);
        r.settings.weatherOverride=true;r.settings.weatherType=2;
        control("snow","snow-overcast");
        CHECK(r.settings.snowOvercast&&r.settings.weatherOverride&&r.settings.weatherType==2);
        control("snow","snow-drifts");
        CHECK(r.settings.snowDrifts&&!r.settings.winterGround&&!r.settings.grassSnow);
        control("snow","snow-grass");CHECK(r.settings.grassSnow);
        control("snow","flaris-winter");
        CHECK(r.settings.trees&&r.settings.treeWinterFoliage&&r.settings.winterGround&&r.settings.winterProps);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-flaris-winter.png").c_str()));
        control("snow","flaris-winter");
        CHECK(r.settings.trees&&!r.settings.treeWinterFoliage&&!r.settings.winterGround&&!r.settings.winterProps);
        CHECK(r.settings.treeBark&&r.settings.treeFoliage&&r.settings.grassSnow&&r.settings.snowDrifts);
        r.settings.trees=false;frame();
        control("snow","winter-ground");CHECK(r.settings.winterGround&&!r.settings.trees&&!r.settings.winterProps);
        control("snow","winter-props");CHECK(r.settings.winterProps&&!r.settings.trees);
        control("snow","tree-winter-foliage");CHECK(r.settings.treeWinterFoliage&&r.settings.trees);
        selectItem("puddles");
        r.settings.puddles=false;control("puddles","enabled");CHECK(r.settings.puddles);
        r.settings.puddleCoverage=.9f;
        ImGui::SetScrollY(inspector(),inspector()->ScrollMax.y);frame();frame();
        control("puddles","reset-section");
        CHECK(r.settings.puddles && r.settings.puddleCoverage==Settings{}.puddleCoverage);
        CHECK(r.settings.language==static_cast<Language>(language));
        ImGui::SetScrollY(inspector(),0);frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-puddles.png").c_str()));
        const auto puddleDisplay=io.DisplaySize;io.DisplaySize={334,400};r.centerPanel=true;frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-puddles-narrow.png").c_str()));
        ImGui::SetScrollY(inspector(),inspector()->ScrollMax.y);frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-puddles-narrow-bottom.png").c_str()));
        io.DisplaySize=puddleDisplay;r.centerPanel=true;frame();frame();
        selectItem("understory");
        control("understory","tall-grass");
        CHECK(r.settings.understoryGrass&&!r.settings.understoryBush&&!r.settings.understoryFlowers);
        control("understory","bush");
        CHECK(r.settings.understoryGrass&&r.settings.understoryBush&&!r.settings.understoryFlowers);
        control("understory","bush-varieties");
        CHECK(r.settings.understoryBushVarieties);
        ImGui::ActivateItemByID(numeric("understory",r.settings.understoryBushFrequency));frame();input("155");
        CHECK(r.settings.understoryBushFrequency==155&&r.settings.understoryGrassFrequency==50);
        ImGui::SetScrollY(inspector(),inspector()->ScrollMax.y);frame();frame();
        control("understory","flowering-grass");CHECK(r.settings.understoryFlowers);
        ImGui::ActivateItemByID(numeric("understory",r.settings.understoryFlowersFrequency));frame();input("45");
        CHECK(r.settings.understoryFlowersFrequency==45&&r.settings.understoryBushFrequency==155);
        control("understory","reset-section");
        CHECK(r.settings.understoryGrass&&r.settings.understoryBush&&r.settings.understoryFlowers&&
              r.settings.understoryBushVarieties&&
              r.settings.understoryBushFrequency==100&&r.settings.understoryFlowersFrequency==100);
        ImGui::SetScrollY(inspector(),0);frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-understory.png").c_str()));
        control("understory","bush-varieties");
        CHECK(!r.settings.understoryBushVarieties);
        r.editorPage=2;r.editorSelection[2]=3;r.sceneSelection=3;
        r.settings.localLighting=true;r.settings.characterLights=false;frame();frame();
        control("local","character-lights");CHECK(r.settings.characterLights);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-character-lights.png").c_str()));
        control("local","reset-section");CHECK(!r.settings.characterLights);
        r.editorPage=2;r.editorSelection[2]=10;r.sceneSelection=10;r.settings.sfx=true;frame();frame();
        r.settings.sceneQuality=false;r.settings.sfxSmoothAura=true;
        control("particles","smooth-aura");CHECK(!r.settings.sfxSmoothAura&&!r.settings.sceneQuality);
        control("particles","smooth-aura");CHECK(r.settings.sfxSmoothAura&&!r.settings.sceneQuality);
        ImGui::SetScrollY(inspector(),0);frame();frame();
        const auto particlePanel=inspector()->Pos;
        io.AddMousePosEvent(particlePanel.x+35,particlePanel.y+34+44+10);
        for(int hover=0;hover<12;++hover)frame();
        CHECK(activeWindow("##Tooltip"));
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-refinement-help.png").c_str()));
        io.AddMousePosEvent(-FLT_MAX,-FLT_MAX);frame();
        const auto colorOpen=ImHashStr("open",0,ImHashStr("aura-color",0,inspector()->GetID("particles")));
        ImGui::ActivateItemByID(colorOpen);frame();frame();
        CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        auto *colors=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;CHECK(colors);
        r.settings.sfxAuraCustomColor=false;
        r.settings.sfxAuraR=.16f;r.settings.sfxAuraG=.62f;r.settings.sfxAuraB=1;frame();
        const auto &style=ImGui::GetStyle();const float bars=13+style.FramePadding.y*2;
        const float sv=260-bars-style.ItemInnerSpacing.x;
        click(colors->Pos.x+colors->WindowPadding.x+(sv+bars)*.5f+sv*.46f,
              colors->Pos.y+colors->WindowPadding.y+13+18+style.ItemSpacing.y*2+sv*.5f);
        CHECK(r.settings.sfxAuraCustomColor&&r.settings.sfxAuraR>r.settings.sfxAuraG+.1f&&r.settings.sfxAuraR>r.settings.sfxAuraB+.1f);
        for(const auto channel: {std::pair{"##red",17},std::pair{"##green",34},std::pair{"##blue",51}}){
            ImGui::ActivateItemByID(ImHashStr(channel.first,0,colors->GetID("rgb")));frame();input(std::to_string(channel.second).c_str());
        }
        CHECK(std::abs(r.settings.sfxAuraR-17.f/255)<.000001f&&std::abs(r.settings.sfxAuraG-34.f/255)<.000001f&&std::abs(r.settings.sfxAuraB-51.f/255)<.000001f);
        activate(colors,"##hex");input("#a1b2c3");
        CHECK(std::abs(r.settings.sfxAuraR-161.f/255)<.000001f&&std::abs(r.settings.sfxAuraG-178.f/255)<.000001f&&std::abs(r.settings.sfxAuraB-195.f/255)<.000001f);
        const auto chosen=r.settings;
        activate(colors,"##hex");input("12");
        CHECK(r.settings.sfxAuraR==chosen.sfxAuraR&&r.settings.sfxAuraG==chosen.sfxAuraG&&r.settings.sfxAuraB==chosen.sfxAuraB);
        activate(colors,"###native");CHECK(!r.settings.sfxAuraCustomColor&&r.settings.sfxAuraR==chosen.sfxAuraR);
        activate(colors,"custom");CHECK(r.settings.sfxAuraCustomColor);
        io.AddMousePosEvent(-FLT_MAX,-FLT_MAX);frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-aura-color.png").c_str()));
        CHECK(colors->Pos.x>=0&&colors->Pos.x+colors->Size.x<=io.DisplaySize.x&&colors->Pos.y>=0&&colors->Pos.y+colors->Size.y<=io.DisplaySize.y);
        ImGui::ClosePopupToLevel(0,true);frame();
        r.settings.sfxSmoothAura=false;
        ImGui::SetScrollY(inspector(),inspector()->ScrollMax.y);frame();frame();
        control("particles","reset-section");CHECK(r.settings.sfxSmoothAura&&!r.settings.sfxAuraCustomColor&&r.settings.sfx&&r.settings.language==static_cast<Language>(language));
        const auto colorDisplay=io.DisplaySize;io.DisplaySize={334,400};r.centerPanel=true;frame();frame();
        ImGui::SetScrollY(inspector(),inspector()->ScrollMax.y);frame();frame();
        ImGui::ActivateItemByID(ImHashStr("open",0,ImHashStr("aura-color",0,inspector()->GetID("particles"))));frame();frame();
        CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        auto *smallColors=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        CHECK(smallColors->Pos.x>=0&&smallColors->Pos.y>=0&&smallColors->Pos.x+smallColors->Size.x<=334&&smallColors->Pos.y+smallColors->Size.y<=400);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-aura-color-narrow.png").c_str()));
        ImGui::ClosePopupToLevel(0,true);io.DisplaySize=colorDisplay;r.centerPanel=true;frame();frame();
        ImGui::ActivateItemByID(ImHashStr("open",0,ImHashStr("weapon-color",0,inspector()->GetID("particles"))));frame();frame();
        CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        auto *weaponColors=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        const auto armorBefore=r.settings;
        activate(weaponColors,"##hex");input("FF9900");
        CHECK(r.settings.sfxWeaponCustomColor&&r.settings.sfxWeaponR==1&&r.settings.sfxWeaponG==.6f&&r.settings.sfxWeaponB==0);
        CHECK(r.settings.sfxAuraCustomColor==armorBefore.sfxAuraCustomColor&&r.settings.sfxAuraR==armorBefore.sfxAuraR&&r.settings.sfxAuraG==armorBefore.sfxAuraG&&r.settings.sfxAuraB==armorBefore.sfxAuraB);
        io.AddMousePosEvent(-FLT_MAX,-FLT_MAX);frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-weapon-color.png").c_str()));
        ImGui::ClosePopupToLevel(0,true);frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-equipment-colors.png").c_str()));
        ImGui::SetScrollY(inspector(),inspector()->ScrollMax.y);frame();frame();
        control("particles","##skate-trail");CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-skate-styles.png").c_str()));
        auto *skateStyles=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        const int ribbons=2;
        ImGui::ActivateItemByID(ImHashStr("###option",0,ImHashData(&ribbons,sizeof(ribbons),skateStyles->IDStack.back())));frame();frame();
        CHECK(r.settings.skateTrailStyle==2);
        ImGui::ActivateItemByID(ImHashStr("open",0,ImHashStr("skate-color",0,inspector()->GetID("particles"))));frame();frame();
        CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        auto *skateColors=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        activate(skateColors,"##hex");input("#FF651F");
        CHECK(r.settings.skateTrailCustomColor&&r.settings.skateTrailR==1&&
              std::abs(r.settings.skateTrailG-101.f/255)<.000001f&&std::abs(r.settings.skateTrailB-31.f/255)<.000001f);
        CHECK(r.settings.sfxWeaponG==.6f&&r.settings.sfxAuraR==armorBefore.sfxAuraR);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-skate-color.png").c_str()));
        ImGui::ClosePopupToLevel(0,true);frame();
        for(int newStyle:{4,5}) {
            control("particles","##skate-trail");CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
            auto *choices=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
            ImGui::ActivateItemByID(ImHashStr("###option",0,ImHashData(&newStyle,sizeof(newStyle),choices->IDStack.back())));frame();frame();
            CHECK(r.settings.skateTrailStyle==float(newStyle)&&r.settings.skateTrailCustomColor&&r.settings.skateTrailR==1);
        }
        ImGui::SetScrollY(inspector(),inspector()->ScrollMax.y);frame();frame();
        control("particles","##skate-particles");CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-skate-particles.png").c_str()));
        auto *particleChoices=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        const int triangles=3;
        ImGui::ActivateItemByID(ImHashStr("###option",0,ImHashData(&triangles,sizeof(triangles),particleChoices->IDStack.back())));
        frame();frame();CHECK(r.settings.skateParticleStyle==3);
        ImGui::ActivateItemByID(ImHashStr("open",0,ImHashStr("skate-particle-color",0,inspector()->GetID("particles"))));frame();frame();
        CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        auto *particleColors=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        activate(particleColors,"##hex");input("25FF33");
        CHECK(r.settings.skateParticleCustomColor&&r.settings.skateParticleG==1&&
              std::abs(r.settings.skateParticleR-37.f/255)<.000001f&&r.settings.skateTrailR==1&&r.settings.skateTrailStyle==5);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-skate-particle-color.png").c_str()));
        ImGui::ClosePopupToLevel(0,true);frame();
        r.editorPage=9;r.editorSelection[9]=0;frame();frame();
        r.settings.grass=false;control("grass","enabled");CHECK(r.settings.grass);
        control("grass","##grass-style");CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-grass-style-menu.png").c_str()));
        auto *stylePopup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        const int simpleStyle=1;
        ImGui::ActivateItemByID(ImHashStr("###option",0,ImHashData(&simpleStyle,sizeof(simpleStyle),stylePopup->IDStack.back())));frame();frame();
        CHECK(r.settings.grassStyle==1);
        control("grass","reset-section");CHECK(r.settings.grassStyle==Settings{}.grassStyle&&r.settings.grass&&r.settings.grassSnow);
        ImGui::ActivateItemByID(numeric("grass",r.settings.grassDistance));frame();input("55");CHECK(r.settings.grassDistance==55);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-grass-coverage.png").c_str()));
        r.editorSelection[9]=1;frame();frame();
        ImGui::ActivateItemByID(numeric("grass-shape",r.settings.grassHeight));frame();input("0.85");CHECK(r.settings.grassHeight==.85f);
        control("grass-shape","reset-section");CHECK(r.settings.grass&&r.settings.grassHeight==Settings{}.grassHeight&&r.settings.grassDistance==55);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-grass-shape.png").c_str()));
        r.editorSelection[9]=2;frame();frame();CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-grass-2.png").c_str()));
        r.editorSelection[9]=3;r.settings.grassGroundTint=false;frame();frame();
        control("grass-color","grass-ground-tint");CHECK(r.settings.grassGroundTint);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-grass-3.png").c_str()));
        r.settings.grassStyle=1;frame();frame();
        control("grass-color","grass-ground-tint");CHECK(r.settings.grassGroundTint);
        r.settings.grassStyle=0;frame();frame();
        control("grass-color","reset-section");CHECK(!r.settings.grassGroundTint&&r.settings.grass);
        activate(panel,"##language");frame();CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-language.png").c_str()));ImGui::ClosePopupToLevel(0,true);frame();
        activate(panel,"menu");CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-actions.png").c_str()));ImGui::ClosePopupToLevel(0,true);frame();
        activate(panel,"materials-tab");r.editorSelection[8]=0;frame();frame();
        r.settings.materials=false;control("appearance","enabled");CHECK(r.settings.materials);
        ImGui::ActivateItemByID(numeric("appearance",r.settings.materialStrength));frame();input("0.9");CHECK(r.settings.materialStrength==.9f);
        control("appearance","reset-section");CHECK(r.settings.materials&&r.settings.materialStrength==Settings{}.materialStrength);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-materials.png").c_str()));
        r.editorSelection[8]=1;frame();frame();
        ImGui::ActivateItemByID(numeric("relief",r.settings.materialRelief));frame();input("0.9");CHECK(r.settings.materialRelief==.9f);
        control("relief","reset-section");CHECK(r.settings.materialRelief==Settings{}.materialRelief);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-material-relief.png").c_str()));
        r.editorSelection[8]=2;frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-material-snow.png").c_str()));
        r.editorSelection[8]=3;frame();frame();
        r.settings.sharpening=false;control("microcontrast","enabled");CHECK(r.settings.sharpening);
        ImGui::ActivateItemByID(numeric("microcontrast",r.settings.sharpeningStrength));frame();input("0.8");CHECK(r.settings.sharpeningStrength==.8f);
        ImGui::ActivateItemByID(numeric("microcontrast",r.settings.textureContrast));frame();input("0.9");CHECK(r.settings.textureContrast==.9f);
        control("microcontrast","reset-section");CHECK(r.settings.sharpening&&r.settings.sharpeningStrength==Settings{}.sharpeningStrength&&r.settings.textureContrast==Settings{}.textureContrast&&r.settings.language==static_cast<Language>(language));
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-microcontrast.png").c_str()));control("microcontrast","enabled");CHECK(!r.settings.sharpening);
        r.settings.weatherOverride=true;r.settings.weatherType=2;
        r.settings.shadowFX=true; r.settings.weatherFX=true;
        r.settings.waterV2=false;
        struct View{int page,item;const wchar_t *name;};
        const View views[]={{0,6,L"tone"},{0,9,L"bloom"},{11,0,L"weatherfx"},{10,0,L"shadow"},{10,1,L"shadow-world"},{10,2,L"shadow-actors"},{1,0,L"water"},{1,6,L"reflections"},{1,7,L"trace"},{2,0,L"scene"},{3,0,L"antialiasing"},{4,0,L"time"},{4,1,L"weather"},{5,2,L"interface"},{7,0,L"optimization-shops"},{7,1,L"optimization-decorative"},{7,2,L"optimization-skills"},{7,3,L"optimization-pets"},{7,4,L"visible-players"},{7,5,L"visible-monsters"},{7,6,L"visible-pets"}};
        for(const auto &view:views){r.editorPage=view.page;r.editorSelection[view.page]=view.item;r.sceneSelection=0;frame();frame();CHECK(inspector());CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-"+view.name+L".png").c_str()));}
        r.editorPage=1;
        frame();frame();
        r.settings.weatherFX=false;
        auto *waterRail=activeWindow("/panel-navigation_");
        CHECK(waterRail && !r.settings.waterV2);
        const bool manualWater=r.settings.water;
        activate(waterRail,"water-v2");
        CHECK(r.settings.waterV2 && inspector());
        activate(waterRail,"water-master");
        CHECK(r.settings.water==manualWater);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-water-v2.png").c_str()));
        activate(waterRail,"water-v2");
        CHECK(!r.settings.waterV2 && r.settings.water==manualWater);
        r.editorPage=7;r.editorSelection[7]=5;
        for(float percent:{50.f,100.f,150.f,200.f}) {
            r.settings.monsterDrawPercent=percent;frame();frame();
            CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-actor-distance-"+std::to_wstring(int(percent))+L".png").c_str()));
        }
        r.settings.monsterDrawPercent=100;
        r.editorPage=2;
        r.editorPage=10;r.editorSelection[10]=0;frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-shadow-ranges.png").c_str()));
        r.editorPage=2;
        r.sceneSelection=0;frame();frame();
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-ao-grass.png").c_str()));
        for(int effect=0;effect<11;++effect){r.sceneSelection=effect;frame();frame();CHECK(inspector());}
        io.DisplaySize={334,400};r.centerPanel=true;
        for(int page:{0,1,2,3,4,5,7,8,9,11}){r.editorPage=page;frame();frame();CHECK(inspector());CHECK(inspector()->Size.x>240);CHECK(inspector()->Pos.x>=0&&inspector()->Pos.x+inspector()->Size.x<=334);}
        r.editorPage=7;
        for(int item=0;item<7;++item){r.editorSelection[7]=item;frame();frame();CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-optimization-"+std::to_wstring(item)+L"-narrow.png").c_str()));}
        r.editorPage=11;frame();frame();CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-weatherfx-narrow.png").c_str()));
        r.editorPage=10;r.editorSelection[10]=0;frame();frame();CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-shadow-narrow.png").c_str()));
        r.editorPage=8;r.editorSelection[8]=0;frame();frame();CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-materials-narrow.png").c_str()));
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-narrow.png").c_str()));
        r.editorPage=0;r.editorSelection[0]=6;frame();frame();activate(child(),"##panel-navigation");CHECK(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        auto *navPopup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;CHECK(navPopup->Pos.x>=0&&navPopup->Pos.x+navPopup->Size.x<=334);
        CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-navigation-narrow.png").c_str()));
        ImGui::ActivateItemByID(ImHashStr("###select",0,navPopup->GetID("water")));frame();frame();CHECK(r.editorPage==1);
        io.DisplaySize={800,600};r.centerPanel=true;frame();frame();
    }
    r.editorPage=4;r.editorSelection[4]=0;r.settings.enabled=false;r.settings.timeOverride=true;r.settings.timeMinutes=1110;frame();frame();
    const auto clockID=ImHashStr("##clock",0,ImHashStr("time-of-day",0,inspector()->GetID("time")));
    ImGui::ActivateItemByID(clockID);frame();input("07:45");CHECK(r.settings.timeMinutes==465);
    control("time","reset-section");CHECK(r.settings.timeOverride&&r.settings.timeMinutes==720);
    for(int language=0;language<static_cast<int>(LanguageCount);++language){r.settings.language=static_cast<Language>(language);frame();frame();const std::wstring locale(LanguageCodes[language],LanguageCodes[language]+2);CHECK(Screenshot(d,(L"build/ui-integrated/"+locale+L"-time-without-effects.png").c_str()));}

    DeleteFileW((ModuleDirectory()+L"FENB-presets\\Тест воды.ini").c_str());
    // Production modal: stable translated IDs, one notification per version,
    // download-in-background -> restart prompt, and narrow-screen wrapping.
    r.editorPage=0;
    r.settings.enabled=true;
    for(int language=0;language<static_cast<int>(LanguageCount);++language) {
        r.settings.language=static_cast<Language>(language);
        const std::wstring locale(LanguageCodes[language],LanguageCodes[language]+2);
        r.updateNotified.clear();
        UpdateTestAccess::set(r.updater,UpdateState::Available,"0.4c");
        frame();frame();
        auto *modal=ImGui::FindWindowByName("###fenb-update");
        CHECK(modal && modal->WasActive);
        for(int settle=0;settle<30;++settle) frame(); // Inspect the fully faded modal backdrop.
        CHECK(std::abs(modal->Pos.x+modal->Size.x*.5f-(panel->Pos.x+panel->Size.x*.5f))<2);
        auto path=std::wstring(L"build/ui-integrated/")+(locale+L"-update.png");
        CHECK(Screenshot(d,path.c_str()));
        auto later="###text-"+std::to_string(static_cast<int>(UiText::UpdateLater));
        activate(modal,later.c_str());frame();CHECK(!modal->WasActive);
        frame();CHECK(!modal->WasActive);
        UpdateTestAccess::set(r.updater,UpdateState::Ready,"0.4c");frame();frame();
        CHECK(modal->WasActive);
        path=std::wstring(L"build/ui-integrated/")+(locale+L"-update-restart.png");
        CHECK(Screenshot(d,path.c_str()));
        io.DisplaySize={360,400};frame();frame();
        CHECK(modal->Pos.x>=0 && modal->Pos.x+modal->Size.x<=360);
        CHECK(modal->Pos.y>=0 && modal->Pos.y+modal->Size.y<=400);
        path=std::wstring(L"build/ui-integrated/")+(locale+L"-update-narrow.png");
        CHECK(Screenshot(d,path.c_str()));
        activate(modal,later.c_str());
        io.DisplaySize={800,600};frame();
        UpdateTestAccess::set(r.updater,UpdateState::Installed,"0.4b",true);
        r.updateDialog=true;frame();frame();
        CHECK(modal->WasActive);
        path=std::wstring(L"build/ui-integrated/")+(locale+L"-update-rollback.png");
        CHECK(Screenshot(d,path.c_str()));
        activate(modal,later.c_str());
        UpdateTestAccess::set(r.updater,UpdateState::Idle);
        UpdateTestAccess::set(r.updater,UpdateState::Available,"0.4c",true);
        UpdateTestAccess::mod(r.updater);r.updateDialog=true;frame();frame();
        CHECK(modal->WasActive);
        path=std::wstring(L"build/ui-integrated/")+(locale+L"-update-modloader.png");
        CHECK(Screenshot(d,path.c_str()));
        const auto installId="###text-"+std::to_string(static_cast<int>(UiText::UpdateInstall));
        activate(modal,installId.c_str());frame();
        CHECK(r.updater.status().state==UpdateState::Available);
        io.DisplaySize={360,400};frame();frame();
        CHECK(modal->Pos.x>=0 && modal->Pos.x+modal->Size.x<=360);
        CHECK(modal->Pos.y>=0 && modal->Pos.y+modal->Size.y<=400);
        path=std::wstring(L"build/ui-integrated/")+(locale+L"-update-modloader-narrow.png");
        CHECK(Screenshot(d,path.c_str()));
        const auto closeId="###text-"+std::to_string(static_cast<int>(UiText::ModUpdateClose));
        activate(modal,closeId.c_str());frame();CHECK(!modal->WasActive);
        io.DisplaySize={800,600};frame();
        UpdateTestAccess::set(r.updater,UpdateState::Idle);
    }
    ImGui_ImplDX9_Shutdown();ImGui::DestroyContext();DestroyWindow(window);DeleteFileW(r.configPath.c_str());
    puts("PASS: integrated UI gestures, language, profiles, update/restart/rollback dialogs and page captures.");
}
