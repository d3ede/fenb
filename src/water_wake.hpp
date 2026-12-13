#pragma once
#include "common.hpp"
#include <array>
#include <cstdint>

// The client submits the same horizontal ring at a fixed world position
// with increasing scale. Keep its heading and impact stable even when the
// camera or the runner turns. Do not retain native buffers or actor pointers.
namespace water_wake {
struct Contact {
    float x=0, y=0, z=0, forwardX=0, forwardZ=1;
    float scale=0, phase=0, age=0;
    bool impact=false, moving=false;
    ULONGLONG seen=0;

    D3DMATRIX transform() const {
        const float radius=(.50f+1.08f*age*(2-age))*(impact?1.40f:1.f);
        float dx=forwardX*radius, dz=forwardZ*radius;
        return {{{-dz,0,dx,0, dx,0,dz,0, 0,1,0,0, x,y,z,1}}};
    }
};

class Motion {
    std::array<Contact,64> contacts_{};
    uint64_t world_=0;
    ULONGLONG now_=0, sampled_=0, peakTime_=0;
    float x_=0, z_=0, peak_=0, dx_=0, dz_=0;
    bool tracked_=false, moving_=false, descending_=false;
    float player_[3]{};

public:
    void frame(const float *position, uint64_t world, ULONGLONG now) {
        if (world!=world_ || now-now_>500) *this={};
        world_=world;
        now_=now;
        if (!position) {
            tracked_=moving_=descending_=false;
            return;
        }
        std::copy_n(position,3,player_);
        float dx=position[0]-x_, dz=position[2]-z_;
        float distance=std::sqrt(dx*dx+dz*dz);
        if (!tracked_ || distance>8.f) {
            tracked_=true;
            moving_=descending_=false;
            peak_=position[1];
            peakTime_=sampled_=now;
            x_=position[0];
            z_=position[2];
            return;
        }
        if (position[1]>=peak_ || now-peakTime_>650) {
            peak_=position[1];
            peakTime_=now;
        }
        descending_=peak_-position[1]>.40f;
        if (distance>.045f) {
            dx_=dx/distance;
            dz_=dz/distance;
            x_=position[0];
            z_=position[2];
            moving_=true;
            sampled_=now;
        } else if (now-sampled_>145) moving_=false;
    }

    Contact sample(const D3DMATRIX &world, float scale) {
        // Observed watercircle keys start at 0.2 and grow by 0.196 per tick.
        // Fade after about four steps, well before the native quad disappears.
        const float age=std::clamp((scale-.2f)/3.6f,0.f,1.f);
        const float x=world._41, y=world._42, z=world._43;
        Contact *slot=&contacts_[0];
        for (auto &entry:contacts_) {
            if (entry.scale>0 && now_-entry.seen<450 &&
                std::abs(x-entry.x)<.015f && std::abs(y-entry.y)<.015f && std::abs(z-entry.z)<.015f) {
                if (scale+.05f>=entry.scale) {
                    entry.scale=scale;
                    entry.age=age;
                    entry.seen=now_;
                    return entry;
                }
                slot=&entry;
                break;
            }
            if (!entry.scale || entry.seen<slot->seen) slot=&entry;
        }
        const float dx=player_[0]-x, dz=player_[2]-z;
        const bool local=tracked_ && dx*dx+dz*dz<4.f && std::abs(player_[1]-y)<2.f;
        Contact c;
        c.x=x; c.y=y; c.z=z;
        c.phase=std::fmod(x*4.13f+z*2.7f,6.2831853f);
        c.seen=now_; c.age=age; c.scale=scale;
        c.moving=local && moving_;
        if (c.moving) { c.forwardX=dx_; c.forwardZ=dz_; }
        // The player position may not be available on the first frame or
        // for a remote runner. Infer heading only from a nearby older step
        // on this plane. Scale grows monotonically with the native effect.
        if (!tracked_ && age<.24f) {
            float best=1.6f;
            for (const auto &previous:contacts_) {
                const float delta=previous.scale-scale;
                if (delta<.25f || delta>=best || now_-previous.seen>180 ||
                    std::abs(previous.y-y)>.06f) continue;
                const float sx=x-previous.x, sz=z-previous.z;
                const float distance2=sx*sx+sz*sz;
                if (distance2<.09f || distance2>4.f) continue;
                const float inverse=1.f/std::sqrt(distance2);
                c.moving=true;
                c.forwardX=sx*inverse;
                c.forwardZ=sz*inverse;
                best=delta;
            }
        }
        if (local && descending_ && age<.24f && player_[1]<y+.20f) {
            c.impact=true;
            descending_=false;
            peak_=player_[1];
            peakTime_=now_;
        }
        *slot=c;
        return c;
    }
};

// A small camera-facing fan per drop. Simulate in view space using the
// game camera's basis and gravity along world Y. The existing XYZ/TEX1
// declaration carries opacity in U, so no client vertex layout is changed.
struct DropVertex { float x,y,z,opacity,v; };
inline void spray(IDirect3DDevice9 *device, const Contact &c, const D3DMATRIX &view,
                  const D3DMATRIX &projection, bool up) {
    if ((!c.impact && !c.moving) || c.age>.38f) return;
    constexpr int sides=8;
    std::array<DropVertex,43*sides*3> vertices;
    unsigned count=0;
    unsigned seed=unsigned((c.phase+7.f)*7523.f);
    auto random=[&](){seed=1664525u*seed+1013904223u;return (seed>>8)/16777216.f;};
    const float time=c.age*(c.impact?1.4f:1.1f);
    for (int j=0;j<(c.impact?43:11);++j) {
        const float t=time-random()*.068f, angle=random()*6.2831853f;
        const float speed=(.85f+1.47f*random())*(c.impact?1.32f:1.f);
        const float vy=(.9f+1.35f*random())*(c.impact?1.44f:1.f)*.9f;
        const float size=.019f+.72f*(.016f+.027f*random())*(c.impact?1.15f:1.f);
        const float height=t*(vy-6.15f*t);
        if (t<=0 || height<=0) continue;
        const float dx=std::cos(angle), dz=std::sin(angle);
        const float x=c.x+dx*(.11f+speed*t), y=c.y+height+.016f, z=c.z+dz*(.11f+speed*t);
        const float vx=speed*dx, vz=speed*dz, vertical=vy-12.3f*t;
        float u=vx*view._11+vertical*view._21+vz*view._31;
        float v=vx*view._12+vertical*view._22+vz*view._32;
        float speed2=u*u+v*v;
        if (speed2<.0001f) continue;
        float stretch=std::sqrt(1+.15f*speed2);
        float fade=std::min(1.f,height*16);
        DropVertex center{x*view._11+y*view._21+z*view._31+view._41,
                          x*view._12+y*view._22+z*view._32+view._42,
                          x*view._13+y*view._23+z*view._33+view._43,
                          .64f*fade*fade*(3-2*fade)/stretch,0};
        const float radius=size/std::sqrt(speed2);
        u*=radius; v*=radius;
        DropVertex last{center.x-v,center.y+u,center.z,0,0};
        for (int i=1;i<=sides;++i) {
            const float a=i*(6.2831853f/sides), p=std::cos(a), q=stretch*std::sin(a);
            DropVertex next{center.x-v*p+u*q,center.y+u*p+v*q,center.z,0,0};
            vertices[count++]=center;
            vertices[count++]=last;
            vertices[count++]=next;
            last=next;
        }
    }
    if (!count) return;
    Com<IDirect3DVertexBuffer9> stream;
    UINT offset=0,stride=0;
    if (!up && FAILED(device->GetStreamSource(0,stream.out(),&offset,&stride))) return;
    const float mode[]={0,0,0,1};
    device->SetVertexShaderConstantF(0,&projection.m[0][0],4);
    device->SetVertexShaderConstantF(12,mode,1);
    device->SetPixelShaderConstantF(0,mode,1);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,count/3,vertices.data(),sizeof(DropVertex));
    if (!up) device->SetStreamSource(0,stream,offset,stride);
}
} // namespace water_wake
