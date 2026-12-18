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
        // Let the driver own every writable lock, including dynamic discards.
        line=line.replace(/if\(discard_\.reuse\(.*?\)\)return D3D_OK; /,'').replace(/if\(SUCCEEDED\(hr\)\)discard_\.mapped\(.*?\); /,'');
        return line.replace('return hr;','if(SUCCEEDED(hr)&&ppbData)tapeUpload_.lock(real_,OffsetToLock,SizeToLock,*ppbData,Flags); return hr;');
    }
    if(buffer&&name==='Unlock')code='tapeUpload_.commit();';
    if(device&&/^Draw(Indexed)?Primitive(UP)?$/.test(name)){
        draws++;
        code='if(tape::recorder.running){Runtime::finishFans();performance::Submission::barrier();tape::recorder.draw(real_,'+args+');}';
    }
    if(device&&name==='Clear')code='tape::recorder.clear(real_,'+args+');';
    if(device&&/^Reset(Ex)?$/.test(name))code='tape::recorder.close(true);';
    if(device&&/^Present(Ex)?$/.test(name))code='tape::recorder.present(real_,runtime_->settings.enabled);';
    if(swap&&name==='Present')code='if(auto* active=RuntimeFor(owner_)){tape::Ref<IDirect3DDevice9> dev; if(SUCCEEDED(real_->GetDevice(dev.out())))tape::recorder.present(dev.p,active->settings.enabled);}';
    return code?line.replace('noexcept override { ','noexcept override { '+code+' '):line;
});
if(draws!==8||locks!==2)throw Error('Unsupported device proxy layout');
fs.writeFileSync(path,'#include <bit>\n#include "../../tools/frame-lab/capture.hpp"\n'+result.join('\n'));
