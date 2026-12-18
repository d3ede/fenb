// Derive the MSVC renderer from FENB's generated COM surface. Any new method
// is an ordering boundary by default. Keep the upstream and profiling builds
// independent, and stop on generator drift instead of silently omitting hooks.
import fs from 'node:fs';
const [input,output]=process.argv.slice(2);
let type='', touched=0;
const binding={
    SetTexture:'texture',SetTransform:'transform',SetStreamSource:'stream',SetIndices:'indices',
    SetVertexShader:'vertex',SetPixelShader:'pixel',SetVertexDeclaration:'declaration',
    SetVertexShaderConstantF:'constants',SetFVF:'format'
};
const draw={DrawPrimitive:'linear',DrawPrimitiveUP:'upload',DrawIndexedPrimitive:'indexed'};
const file=fs.readFileSync(input,'utf8').replace(/\r/g,'').split('\n').map(line=>{
    let m=line.match(/^class Proxy_(\w+) final/);
    if(m)type=m[1];
    const dev=/^IDirect3DDevice9(Ex)?$/.test(type);
    const block=type==='IDirect3DStateBlock9';
    if(type==='IDirect3DIndexBuffer9'&&line==='public:')return '    performance::IndexMirror copy_;\n    performance::IndexMirror* indexCopy() override {return &copy_;}\npublic:';
    if(type==='IDirect3DVertexBuffer9'&&line==='public:')return '    performance::Submission::Discard discard_;\npublic:';
    if(dev && line==='public:')return '    performance::Submission batch_{real_};\npublic:';
    if(block && line==='public:')return '    performance::RecordedStates shadow_;\n    performance::RecordedStates* recorded() override {return &shadow_;}\npublic:';
    const method=line.match(/STDMETHODCALLTYPE (\w+)\((.*?)\) noexcept override \{ /);
    if(!method){
        if(line.includes("STDMETHODCALLTYPE"))throw Error("Unrecognized forwarding method "+type);
        return line;
    }
    const name=method[1],args=method[2].split(',').map(p=>p.match(/(\w+)$/)?.[1]);
    let pre='performance::Submission::barrier(); ';
    if(name==='AddRef')return line;
    // The effect snapshot contains no resources, world matrix across draws,
    // stream bindings or shader constants. Unknown calls always terminate it.
    let boundary='performance::EffectReads::barrier(); ';
    // Preserve native order. Only world and tint can change within a
    // particle run. Even a getter must see the original native pipeline.
    const drain='if(performance::MaterialStates::pendingFan)performance::FanInputs::drain(); ';
    let fan=drain+'if(Runtime::fanOwner)Runtime::finishFans(); ';
    if(dev && (name==='SetTransform'||name==='SetRenderState')){
        const key=name==='SetTransform'?'D3DTS_WORLD':'D3DRS_TEXTUREFACTOR';
        const world=name==='SetTransform';
        const write=world?'fanWorld(*'+args[1]+')':'fanTint('+args[1]+')';
        fan=drain+'if(Runtime::fanOwner){if(Runtime::fanOwner==runtime_.get() && '+args[0]+'=='+key+
            (world?' && '+args[1]:'')+'){runtime_->'+write+';return D3D_OK;} Runtime::finishFans();} ';
    }
    // An identical setter is not a transition. Preserve the active input
    // window without skipping getters, real changes or state-block records.
    if(dev && ['SetRenderState','SetTextureStageState','SetTexture','SetStreamSource',
               'SetVertexShader','SetPixelShader','SetFVF','SetVertexDeclaration'].includes(name)){
        const [a,b,c,d]=args;
        const same={
            SetRenderState:'performance::FanInputs::scalar(this,real_,'+a+','+b+')',
            SetTextureStageState:'performance::FanInputs::stage(real_,'+a+','+b+','+c+')',
            SetTexture:'performance::FanInputs::texture(real_,fx,'+a+',Unwrap('+b+'))',
            SetStreamSource:'performance::FanInputs::stream(batch_,fx,'+a+',Unwrap('+b+'),'+c+','+d+')',
            SetVertexShader:'!'+a, SetPixelShader:'!'+a, SetFVF:a+'==0x102 && performance::FanInputs::set(this,performance::FanInputs::declaration,false)',
            SetVertexDeclaration:'!'+a+' && performance::FanInputs::set(this,performance::FanInputs::declaration,true)'
        }[name];
        const gate=name==='SetRenderState'?a+'!=D3DRS_TEXTUREFACTOR && ':'';
        fan='if('+gate+'(Runtime::fanOwner || batch_.collectingFans())){auto *fx=Runtime::fanOwner; '+
            'if((!fx || fx==runtime_.get()) && (!performance::MaterialStates::pendingFan || performance::MaterialStates::pendingFan==this) && '+same+')return D3D_OK;} '+fan;
    }
    if(dev && name==='DrawPrimitive'){
        const [type,first,n]=args;
        fan=drain+'if(Runtime::fanOwner){HRESULT r; if(Runtime::fanOwner==runtime_.get() && '+type+'==D3DPT_TRIANGLEFAN && !'+first+' && '+n+'==2 && runtime_->drawFan(r))return r; Runtime::finishFans();} ';
    }
    if(dev){
        if(name in draw || ['DrawIndexedPrimitiveUP','SetTexture','SetStreamSource',
             'SetIndices','SetVertexShaderConstantF','SetPixelShaderConstantF'].includes(name))boundary='';
        if(name==='SetTransform')boundary='if('+args[0]+'!=D3DTS_WORLD)'+boundary;
        for(const [setter,invalidator] of Object.entries({
            SetRenderState:'renderWrite', SetTextureStageState:'stageWrite', SetSamplerState:'samplerWrite'
        })) if(name===setter)
            boundary='performance::EffectReads::'+invalidator+'('+args.slice(0,-1).join(',')+'); ';
    }
    const change=(x,y)=>{
        if(!line.includes(x))throw Error('Missing '+name+' '+x);
        line=line.replace(x,y);touched++;
    };
    if(block&&(name==='Apply'||name==='Capture')){
        touched++;
        return line.split('noexcept override {')[0]+'noexcept override { '+fan+boundary+'return performance::BlockFlow::'+
            name.toLowerCase()+'(RuntimeFor(owner_),real_,shadow_); }';
    }
    if(type==='IDirect3DIndexBuffer9'&&name==='Lock'){
        change('rt->surfaceBarrier();','rt->surfaceBarrier({nullptr,real_});');
        pre='performance::Submission::changed(); ';
        change('return hr;','if(SUCCEEDED(hr))copy_.begin(real_,OffsetToLock,SizeToLock,ppbData,Flags);return hr;');
    }
    if(type==='IDirect3DIndexBuffer9'&&name==='Unlock'){
        pre='performance::Submission::changed(); copy_.copy(); ';
        change('return hr;','copy_.finish(hr);return hr;');
    }
    if(type==='IDirect3DVertexBuffer9'&&name==='Lock'){
        change('rt->surfaceBarrier();','rt->surfaceBarrier({real_,nullptr});');
        change('rt&&rt->settings.enabled&&rt->settings.grass',
               'rt&&((rt->settings.enabled&&rt->settings.grass)||performance::engineEnabled()),!(rt&&rt->settings.enabled&&rt->settings.grass)');
        pre='if(discard_.reuse(real_,OffsetToLock,SizeToLock,ppbData,Flags))return D3D_OK; performance::Submission::bufferWrite(); ';
        change('return hr;','if(SUCCEEDED(hr))discard_.mapped(real_,OffsetToLock,SizeToLock,ppbData,Flags); return hr;');
    }
    if(type==='IDirect3DVertexBuffer9'&&name==='Unlock'){
        pre='if(discard_.staging)return discard_.finish(real_); discard_.unmap(real_); ';
        change('return hr;','if(FAILED(hr))performance::Submission::lostUpload(); return hr;');
    }
    if(name==='Release'&&/VertexBuffer|IndexBuffer|Texture|VertexShader|PixelShader|VertexDeclaration/.test(type))
        pre='performance::Submission::changed(); ';
    if(dev){
        if(name==='BeginScene')change('runtime_->scene(true);','{runtime_->scene(true,self_);batch_.beginScene(runtime_->canStreamParticleFan(),runtime_->bypassDrawEffects());}');
        if(name==='EndScene')pre='batch_.end(); ';
        if(name==='Reset'||name==='ResetEx')pre='batch_.reset(); ';
        if(name==='SetStreamSourceFreq')pre='batch_.externalFrequency(); ';
        if(name==='BeginStateBlock'||name==='DrawIndexedPrimitiveUP'||name==='ProcessVertices')pre='performance::Submission::changed(); ';
        if(name==='BeginStateBlock')change('if(SUCCEEDED(hr)) runtime_->recordingStateBlock(true);',
            'if(SUCCEEDED(hr)){batch_.end();runtime_->recordingStateBlock(true);}');
        if(name==='EndStateBlock'){
            change('if(SUCCEEDED(hr)) runtime_->recordingStateBlock(false); ','');
            change('return hr;','if(SUCCEEDED(hr)){runtime_->recordingStateBlock(false, '+args[0]+'?BlockFor(*'+args[0]+'):nullptr);batch_.beginScene(runtime_->canStreamParticleFan(),runtime_->bypassDrawEffects());} return hr;');
        }
        if(name==='CreateStateBlock')
            change('return hr;','if(SUCCEEDED(hr)&&'+args[1]+')runtime_->blockCreated(BlockFor(*'+args[1]+'),'+args[0]+'); return hr;');
        if(name in binding){
            pre='';
            if(name==='SetVertexDeclaration')change('runtime_->invalidateDrawState();','runtime_->drawDeclaration();');
            if(name==='SetVertexShader')pre='if('+args[0]+' && runtime_->directCharacters())batch_.enterOverlay(); ';
            if(name==='SetIndices')change('real_->SetIndices(', 'batch_.indices(IndicesFor('+args[0]+'),');
            else change('real_->'+name+'(','batch_.'+binding[name]+'(');
        }
        if(['SetRenderState','SetSamplerState','SetTextureStageState'].includes(name)){
            pre='';
            if(name==='SetRenderState')change('[&](){return real_->SetRenderState(', '[&](){return batch_.render(');
            else if(name==='SetTextureStageState')change('[&](){return real_->SetTextureStageState(', '[&](){return batch_.stage(');
            else change('[&](){return real_->','[&](){performance::Submission::barrier();return real_->');
        }
        if(name.startsWith('Draw')&&line.includes('runtime_->beforeDraw(')){
            // The early return above the capture path keeps FX-off draws cheap.
            // End the scope at the forwarding method's return, including failed draws.
            if(!line.includes('bypassDrawEffects()) return '))throw Error('Missing draw boundary '+name);
            line+=' performance::EffectReads reads(real_,runtime_->shareEffectReads());';
            // beforeDraw only discovers world/HUD transitions for the FX path.
            line=line.replace(/if \((\w+)\) runtime_->beforeDraw\(/,'if ($1 && !runtime_->bypassDrawEffects()) runtime_->beforeDraw(');
        }
        if(name in draw){
            pre='if(!runtime_->bypassDrawEffects()) {batch_.flush();batch_.forget();} else batch_.enterOverlay(); ';
            if(name==='DrawIndexedPrimitive'){
                const [type,base,lo,count,start,n]=args;
                const geometry='{'+[type,start,n,lo,count,base,'true'].join(',')+'}';
                pre='bool prop=false; if(batch_.nativeBindings() && runtime_->rejectNative('+geometry+'))return D3D_OK; '+
                    'if(batch_.nativeBindings() && runtime_->directMesh('+geometry+',prop)) {'+
                    'if(prop){batch_.flush();batch_.forget();return runtime_->drawProp('+geometry+');} '+
                    'batch_.enterOverlay();return batch_.indexed('+args.join(',')+');} '+pre;
            }
            change('real_->'+name+'(', 'batch_.'+draw[name]+'(');
            if(name==='DrawPrimitive')
                change('particle_buffer::drawSystemFan(real_)','batch_.nativeFan()');
        }
    }
    if(dev&&!['SetRenderState','SetTextureStageState','SetSamplerState','BeginStateBlock','EndStateBlock'].includes(name))
        pre='if(runtime_->recordingCommands())++performance::RecordedStates::otherCommands; '+pre;
    pre='if(performance::MaterialStates::pendingRestore)performance::BlockFlow::settle(); '+pre;
    return line.replace('noexcept override { ','noexcept override { '+fan+boundary+pre);
}).join('\n');
if(touched!==53)throw Error('Unexpected forwarding surface '+touched);
fs.writeFileSync(output,'#include "performance/engine_switch.hpp"\n#include "performance/fan_inputs.hpp"\n'+file);
