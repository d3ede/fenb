#pragma once
#include "common.hpp"
#include "visual_transform.hpp"

namespace flycam {
using visual_transform::Vec;
constexpr float rad=.01745329252f;
struct Flight {
    Vec eye{}, velocity{};
    float yaw=0, pitch=0, aim=0, tilt=0;
    float speed=8, sensitivity=1, fov=0, nativeFov=0;
    bool smooth=false, clean=false, invisible=false;
    float repeat=0;
    int direction=0;
    bool start(Vec position,Vec target) {
        const auto v=target-position;
        if(!std::isfinite(dot(v,v)) || dot(v,v)<.000001f)return false;
        eye=position;
        yaw=aim=std::atan2(v.x,v.z);
        pitch=tilt=std::atan2(v.y,std::hypot(v.x,v.z));
        return true;
    }
    Vec forward() const {
        return {std::sin(yaw)*std::cos(pitch),std::sin(pitch),std::cos(yaw)*std::cos(pitch)};
    }
    D3DMATRIX viewMatrix(bool sky) const {
        const auto z=forward();
        const Vec x{std::cos(yaw),0,-std::sin(yaw)};
        const auto y=cross(z,x);
        const Vec p=sky?Vec{}:eye;
        D3DMATRIX m{};
        m._11=x.x;m._12=y.x;m._13=z.x;
        m._21=x.y;m._22=y.y;m._23=z.y;
        m._31=x.z;m._32=y.z;m._33=z.z;
        m._41=-dot(x,p);m._42=-dot(y,p);m._43=-dot(z,p);m._44=1;
        return m;
    }
    void mouse(float dx,float dy) {
        aim+=dx*.0023f*sensitivity;
        tilt=std::clamp(tilt-dy*.0023f*sensitivity,-89.f*rad,89.f*rad);
    }
    void wheel(int steps,bool zoom,bool reset) {
        if(zoom)fov=reset?0:std::clamp((fov?fov:nativeFov)-steps*2.f,15.f,110.f);
        else sensitivity=reset?1:std::clamp(sensitivity*std::exp2(steps/6.f),.1f,5.f);
    }
    void accelerate(int sign) {
        speed=std::clamp(speed*std::exp2(sign/4.f),.25f,128.f);
    }
    bool tick(float dt,int side,int up,int ahead,bool boost,int speedKey) {
        dt=std::clamp(dt,0.f,.1f);
        bool changed=false;
        if(speedKey!=direction) {
            if(speedKey){accelerate(speedKey);changed=true;}
            direction=speedKey;repeat=.3f;
        } else if(speedKey && (repeat-=dt)<=0) {
            accelerate(speedKey);repeat+=.08333f;changed=true;
        }
        const float blend=smooth?-std::expm1(-dt/.115f):1.f;
        yaw+=(aim-yaw)*blend;
        pitch+=(tilt-pitch)*blend;
        const Vec right{std::cos(yaw),0,-std::sin(yaw)};
        Vec input=forward()*float(ahead)+right*float(side)+Vec{0,float(up),0};
        const Vec goal=input*(speed*(boost?4.f:1.f)/std::max(1.f,std::sqrt(dot(input,input))));
        // Integrate the exponential ramp analytically, including coast after release.
        eye=eye+goal*dt+(velocity-goal)*(smooth?.115f*blend:0.f);
        velocity=lerp(velocity,goal,blend);
        return changed;
    }
};
}
