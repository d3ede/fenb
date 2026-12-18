// Called only by the explicit lab build. Instrument the public D3D9
// forwarding boundary, leaving FENB's own internal draws outside the tape.
import fs from 'node:fs';
const path=process.argv[2];
let device=false,buffer=false,swap=false,draws=0,locks=0;
const result=fs.readFileSync(path,'utf8').split('\n').map(line=>{
    const cls=line.match(/^class Proxy_(\w+) final/);
    if(cls) {
        device=/^IDirect3DDevice9(Ex)?$/.test(cls[1]);
        buffer=/^IDirect3D(Vertex|Index)Buffer9$/.test(cls[1]);
        swap=cls[1]==='IDirect3DSwapChain9';
    }
    if(buffer&&line==='public:')return '    tape::Upload tapeUpload_;\npublic:';
    const method=line.match(/STDMETHODCALLTYPE (\w+)\((.*?)\) noexcept override \{ /);
    if(!method)return line;
    const [,name,params]=method;
    const args=params.split(',').map(p=>p.match(/(\w+)$/)?.[1]).join(',');
    let code='';
    if(buffer&&name==='Lock'){
        locks++;
        // Preserve the live DISCARD behavior. Both the driver's pointer and
        // a staged pointer are valid sources until Unlock.
        line=line.replace(/(if\(discard_\.reuse\(.*?\)\))return D3D_OK; /,
            '$1{if(ppbData)tapeUpload_.lock(real_,OffsetToLock,SizeToLock,*ppbData,Flags);return D3D_OK;} ');
        return line.replace('return hr;','if(SUCCEEDED(hr)&&ppbData)tapeUpload_.lock(real_,OffsetToLock,SizeToLock,*ppbData,Flags); return hr;');
    }
    if(buffer&&name==='Unlock')code='tapeUpload_.commit();';
    if(device&&name==='BeginScene')code='lab::session.begin(real_);';
    if(device&&name==='SetRenderTarget')code='if(lab::session.mine()){++lab::session.now->targets;lab::session.target();}';
    if(device&&['SetVertexDeclaration','SetVertexShader','SetFVF'].includes(name)){
        code='if(lab::session.mine())++lab::session.now->resets;';
        // Outside a state block, track successful format changes instead of
        // asking the driver for the format and the shader on every mesh.
        const effect=name==='SetVertexShader'?'shader('+args+'!=nullptr)':
                        'format('+(name==='SetVertexDeclaration'?'0':args)+')';
        if(!line.includes('return hr;'))throw Error('Missing layout result '+name);
        line=line.replace('return hr;','if(lab::session.now&&SUCCEEDED(hr)&&!runtime_->recordingCommands())lab::session.'+effect+'; return hr;');
    }
    if(!device&&name==='Apply')code='if(lab::session.mine())lab::session.layout=false;';
    const counter={
        SetTexture:'binds',SetIndices:'binds',SetStreamSource:'binds',
        SetTransform:'transforms',SetRenderState:'renderStates',SetSamplerState:'renderStates',
        SetTextureStageState:'renderStates',SetVertexShaderConstantF:'constants',SetPixelShaderConstantF:'constants'
    }[name];
    if(device&&counter) code='if(lab::session.mine())++lab::session.now->'+counter+';';
    if(device){
        const [a,b,c,e]=args.split(',');
        const record={
            SetRenderState:"r.submitState(tape::Render,"+a+",0,"+b+");",
            SetTextureStageState:"r.submitState(tape::Stage,"+a+","+b+","+c+");",
            SetSamplerState:"r.submitState(tape::Sampler,"+a+","+b+","+c+");",
            SetTransform:"if("+b+")r.submitState(tape::Transform,"+a+",0,*"+b+");",
            SetFVF:"r.submitState(tape::Fvf,0,0,"+a+");",
            SetVertexDeclaration:"r.bind(tape::Decl,0,Unwrap("+a+"));",
            SetVertexShader:"r.bind(tape::VS,0,Unwrap("+a+"));",
            SetPixelShader:"r.bind(tape::PS,0,Unwrap("+a+"));",
            SetTexture:"if("+a+"<8)r.bind(tape::Bind,"+a+",Unwrap("+b+"));",
            SetStreamSource:"if(!"+a+")r.bind(tape::Stream,0,Unwrap("+b+"),"+c+","+e+");",
            SetIndices:"r.bind(tape::Index,0,Unwrap("+a+"));",
            SetVertexShaderConstantF:"r.setConstants(tape::VF,"+args+");",
            SetPixelShaderConstantF:"r.setConstants(tape::PF,"+args+");"
        }[name];
        if(record)code+='if(lab::captureInputs&&!runtime_->recordingCommands()){auto &r=tape::recorder;r.input(real_,[&](){'+record+'});}';
        if(name==='SetRenderTarget') code+='if(lab::captureInputs)tape::recorder.inputs=false;';
    }
    if(device&&/^Draw(Indexed)?Primitive(UP)?$/.test(name)){
        draws++;
        const parts=args.split(',');
        const indexed=name.includes('Indexed');
        const n=name.endsWith('UP')?(indexed?3:1):parts.length-1;
        code='if(lab::session.now)lab::session.draw(real_,'+indexed+','+parts[0]+','+parts[n]+');'+
             'if(tape::recorder.running){if(performance::MaterialStates::pendingFan)performance::FanInputs::drain();Runtime::finishFans();performance::Submission::barrier();tape::recorder.draw(real_,'+args+');}';
    }
    if(device&&name==='Clear')code='tape::recorder.clear(real_,'+args+');';
    if(device&&/^Reset(Ex)?$/.test(name))code='lab::session.close();tape::recorder.close(true);';
    if(device&&/^Present(Ex)?$/.test(name))code='tape::recorder.present(real_,runtime_->settings.enabled);';
    if(swap&&name==='Present')code='if(auto* active=RuntimeFor(owner_)){tape::Ref<IDirect3DDevice9> dev; if(SUCCEEDED(real_->GetDevice(dev.out())))tape::recorder.present(dev.p,active->settings.enabled);}';
    return code?line.replace('noexcept override { ','noexcept override { '+code+' '):line;
});
if(draws!==8||locks!==2)throw Error('Unsupported device proxy layout');
fs.writeFileSync(path,'#include <bit>\n#include "session.hpp"\n#include "capture.hpp"\n'+result.join('\n'));
