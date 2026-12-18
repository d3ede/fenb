// Record real submissions after the first complete world draw. Never dereference
// an unknown resource: newly used assets are established by the next snapshot.
// That snapshot also repairs state block changes and overrides of pending input.
bool inputs=false;
unsigned writes=0,unseen=0,scopes=0,scope=0;
std::unordered_map<const void*,DWORD> modelIds;
void group() {
    auto *c=native_refinement::current;
    const unsigned serial=c ? c->labSerial : 0;
    if(serial==scope)return;
    scope=serial;
    if(!serial){emit({Model});return;}
    auto &id=modelIds[c->model];
    if(!id)id=DWORD(modelIds.size());
    emit({Model,c->hasOrigin?12u:0u,id},c->origin);++scopes;
}
template<class T> void submitState(Op op,DWORD a,DWORD b,const T &v){
    static_assert(sizeof(T)<=128);
    auto &old=values[(DWORD(op)<<24)|(a<<8)|b];
    old.len=sizeof(T);memcpy(old.bytes,&v,sizeof(T));
    if(op==Fvf)values.erase(DWORD(Decl)<<24);
    if(op==Decl)values.erase(DWORD(Fvf)<<24);
    emit({op,sizeof(T),a,b,0,0,0,1},&v);
    ++writes;
}
void bind(Op op,DWORD a,void *p,DWORD off=0,DWORD stride=0) {
    DWORD id=0;
    if(p){
        auto it=ids.find(p);
        if(it==ids.end()||!it->second.id){++unseen;return;}
        if(op==Stream||op==Index){
            std::lock_guard lock(guard);
            auto u=uploads.find(p);
            if(u==uploads.end()||u->second->generation!=it->second.gen){++unseen;return;}
        }
        id=it->second.id;
    }
    if(op==Stream){
        DWORD v[]={id,off,stride};
        submitState(op,0,0,v);
    }else submitState(op,a,0,id);
}
void setConstants(Op op,DWORD a,const float *p,DWORD count){
    const DWORD max=op==VF ? 256:224;
    if(!p||!count||a>=max||count>max-a)return;
    auto dst=op==VF?previous.vs:previous.ps;
    memcpy(dst[a],p,count*16);
    emit({op,count*16,a,count,0,0,0,1},p);
    ++writes;
}
template<class F> void input(IDirect3DDevice9 *d,F op) noexcept {
    if(!running||device!=d||!inputs||hud||failed)return;
    try{group();op();}catch(...){failed=true;}
}
