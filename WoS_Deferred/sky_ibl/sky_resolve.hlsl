#include "package/pbr_legacy_bridge.hlsl"
#include "package/sky_ibl.hlsl"
sampler2D NormalShadowSet : register(s1);
sampler2D DiffuseFog : register(s2);
sampler2D SpecularPower : register(s3);
sampler2D SceneDepth : register(s4);
// Still bound from the deferred resolve that runs just before this pass.
sampler2D LightSets : register(s5);
sampler2D AmbientVisibility : register(s8);
float4 InverseVP[4] : register(c0);
float4 Screen : register(c4);
float4 Ambient : register(c28);
// Rain parameters already uploaded by WosDeferred::Flush in the same scope.
float4 RainSurface : register(c40);
float4 RainOrigin : register(c41);
float4 RainReflection : register(c42);
float SkyRainHash(float2 p){return frac(sin(dot(p,float2(127.1,311.7)))*43758.5453);}
float SkyRainNoise(float2 p){
    float2 i=floor(p),f=frac(p);f=f*f*(3-2*f);
    return lerp(lerp(SkyRainHash(i),SkyRainHash(i+float2(1,0)),f.x),
                lerp(SkyRainHash(i+float2(0,1)),SkyRainHash(i+1),f.x),f.y);
}
float2 SkyRainMask(float3 absPos,float3 normal,float rainClass){
    if(RainSurface.x<.5||RainSurface.y<=0)return 0;
    float road=1-step(.25,abs(rainClass-1));
    float body=1-step(.25,abs(rainClass-2));
    float wet=saturate(RainSurface.y)*saturate(road+body);
    float flat=smoothstep(.65,.92,normal.y);
    float2 p=absPos.xz/max(RainReflection.x,.2);
    float field=.7*SkyRainNoise(p)+.3*SkyRainNoise(p*2.71+17.3);
    float threshold=lerp(1.05,.25,saturate(RainSurface.z));
    float puddle=smoothstep(threshold,threshold+.09,field)*flat*road*wet;
    return float2(wet,puddle);
}
float3 SkyRainNormal(float3 world,float3 n,float puddle){
    float2 p=world.xz*2.3;
    float2 cell=floor(p),delta=frac(p)-.5;
    float radius=length(delta),phase=frac(RainOrigin.w*.65+SkyRainHash(cell));
    float ring=sin(45*(radius-phase*.65))*exp(-70*pow(radius-phase*.65,2));
    float2 ripple=delta/max(radius,.01)*ring*(1-phase)*.035*RainSurface.w;
    return normalize(lerp(n,float3(ripple.x,1,ripple.y),puddle));
}
float3 DecodeNormal(float2 packed)
{
    float2 f=packed*2-1;
    float3 n=float3(f,1-abs(f.x)-abs(f.y));float t=saturate(-n.z);
    n.xy+=float2(n.x>=0?-t:t,n.y>=0?-t:t);
    return normalize(n);
}
float4 main(float2 uv:TEXCOORD0):COLOR0
{
    float4 ns=tex2D(NormalShadowSet,uv);
    clip(ns.w-.5);
    float4 rf=tex2D(DiffuseFog,uv),sp=tex2D(SpecularPower,uv);
    float4 p=float4(uv.x*2-1,1-uv.y*2,tex2D(SceneDepth,uv).r,1);
    float4 world=float4(dot(InverseVP[0],p),dot(InverseVP[1],p),dot(InverseVP[2],p),dot(InverseVP[3],p));
    clip(abs(world.w)-1e-8);
    float3 pos=world.xyz/world.w;
    float3 view=-pos*rsqrt(max(dot(pos,pos),1e-12));
    float3 n=DecodeNormal(ns.xy);
    // Texel 31 of the draw's light set: x = rainClass, y = materialClass.
    float4 meta=tex2Dlod(LightSets,float4(31.5/32,(floor(ns.w+.5)+.5)/Screen.z,0,0));
    float2 rain=SkyRainMask(pos+RainOrigin.xyz,n,meta.x);
    if(rain.x>0){
        rf.rgb*=lerp(1,.72,rain.x)*lerp(1,.62,rain.y);
        sp.rgb=lerp(sp.rgb,max(sp.rgb,.28),rain.x);
        sp.a=lerp(sp.a,max(sp.a,96),rain.x);
        n=SkyRainNormal(pos+RainOrigin.xyz,n,rain.y);
    }
    // Facade windows (12) keep the native reflection already in the residual;
    // a sky reflection added here would reflect them twice.
    float materialClass=meta.y;
    WoSPbrSetClass(abs(materialClass-12)<.5?0:materialClass,rain.x);
    WoSSpecularAASetup(n,pos);
    float ao=1-(1-tex2D(AmbientVisibility,uv).r)*saturate(Ambient.x);
    return float4(WoSSkyLighting(n,view,rf.rgb,sp.rgb,sp.a,ao)*saturate(rf.a),0);
}
